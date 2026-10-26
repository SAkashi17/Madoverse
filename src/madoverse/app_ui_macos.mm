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
    if ([level isEqualToString:@"D0"]) return [Str(scene[@"representation"]) isEqualToString:@"planar_image"] ? @"写真（奥行きなし）" : @"平面動画（奥行きなし）";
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

// A short mark in a pill (what a mode needs): grey when it is there, the problem colours when not.
static NSTextField* Chip(NSString* text, BOOL ok) {
    NSTextField* l = ThemeLabel(theme::mono(theme::kLabelSize), ok ? theme::rgb(0x3E3E4A) : theme::problemText());
    l.stringValue = text;
    l.alignment = NSTextAlignmentCenter;
    l.wantsLayer = YES;
    l.layer.backgroundColor = (ok ? theme::hover() : theme::problemGround()).CGColor;
    l.layer.cornerRadius = theme::kModeMarkHeight / 2;
    [l.heightAnchor constraintEqualToConstant:theme::kModeMarkHeight].active = YES;
    [l.widthAnchor constraintEqualToConstant:std::ceil([text sizeWithAttributes:@{NSFontAttributeName : theme::mono(theme::kLabelSize)}].width) + 16].active = YES;
    return l;
}
// A need with how it stands (the mode panel; over the scene in the strip's corner, smaller).
static NSView* NeedChip(const madoverse::ModeNeed& n, BOOL overScene) {
    NSView* dot = [[NSView alloc] init];
    dot.wantsLayer = YES;
    dot.layer.cornerRadius = theme::kCornerDot / 2;
    dot.layer.backgroundColor = (n.ok ? theme::accent() : theme::problemDot()).CGColor;
    [dot.widthAnchor constraintEqualToConstant:theme::kCornerDot].active = YES;
    [dot.heightAnchor constraintEqualToConstant:theme::kCornerDot].active = YES;
    NSTextField* label = ThemeLabel(overScene ? theme::mono(theme::kLabelSize) : theme::body(theme::kTabTextSize), n.ok ? theme::ink() : theme::problemText());
    label.stringValue = NS(overScene ? n.label + " · " + n.state : n.label);
    NSMutableArray* views = [NSMutableArray arrayWithObjects:dot, label, nil];
    if (!overScene) {
        NSTextField* state = ThemeLabel(theme::mono(theme::kLabelSize), n.ok ? theme::textMuted() : theme::problemText());
        state.stringValue = NS(n.state);
        [views addObject:state];
    }
    NSStackView* row = Row(views);
    row.spacing = theme::kButtonGap;
    row.edgeInsets = NSEdgeInsetsMake(0, 12, 0, 12);
    row.wantsLayer = YES;
    const CGFloat h = overScene ? theme::kModeChipHeightSmall : theme::kModeChipHeight;
    row.layer.cornerRadius = h / 2;
    row.layer.backgroundColor = (overScene ? (n.ok ? theme::panel(0.92) : theme::problemGround()) : NSColor.clearColor).CGColor;
    if (!overScene) {
        row.layer.borderWidth = 1;
        row.layer.borderColor = (n.ok ? theme::rgb(0x141414, 0.14) : theme::rgb(0xE9B8AE)).CGColor;
    }
    [row.heightAnchor constraintEqualToConstant:h].active = YES;
    return row;
}
// The pairing's QR code, drawn sharp at side points (CoreImage; the text is never logged).
static NSImage* QRImage(NSString* text, CGFloat side) {
    CIFilter* f = [CIFilter filterWithName:@"CIQRCodeGenerator"];
    [f setValue:[text dataUsingEncoding:NSUTF8StringEncoding] forKey:@"inputMessage"];
    [f setValue:@"M" forKey:@"inputCorrectionLevel"];
    CIImage* code = f.outputImage;
    if (!code || code.extent.size.width <= 0) return nil;
    const CGFloat k = std::floor(side * 2 / code.extent.size.width); // whole device pixels per module
    CIImage* big = [code imageByApplyingTransform:CGAffineTransformMakeScale(k, k)];
    NSCIImageRep* rep = [NSCIImageRep imageRepWithCIImage:big];
    NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(big.extent.size.width / 2, big.extent.size.height / 2)];
    [image addRepresentation:rep];
    return image;
}

// The mode button of the strip's corner (ModeShell.dc.html): "01 窓モード ⌄" on a light pill.
@interface MVModeButton : NSButton
@end
@implementation MVModeButton
- (NSSize)intrinsicContentSize {
    const NSSize s = self.attributedTitle.size;
    return NSMakeSize(std::ceil(s.width) + 30, theme::kModeButtonHeight);
}
@end

// One row of the mode list (Modes.dc.html): its number, title and English name, up to three short
// marks of what it needs; chosen: the panel colour, a soft shadow, a little to the right.
@interface MVModeRowView : NSView
@property(nonatomic, copy) void (^onPick)(void);
@property(nonatomic) BOOL chosen;
@property(nonatomic, strong) NSTextField* number;
@end
@implementation MVModeRowView {
    NSTrackingArea* _area;
    BOOL _inside;
}
- (instancetype)initWithRow:(const madoverse::ModeRow&)r {
    if ((self = [super initWithFrame:NSZeroRect])) {
        self.wantsLayer = YES;
        self.layer.cornerRadius = theme::kModeRowRadius;
        self.layer.shadowColor = theme::shadow().CGColor;
        self.layer.shadowRadius = 14;
        self.layer.shadowOffset = CGSizeMake(0, -6);
        _number = ThemeLabel(theme::mono(theme::kEyebrowSize), theme::textMuted());
        _number.stringValue = NS(r.number);
        [_number.widthAnchor constraintEqualToConstant:24].active = YES;
        NSTextField* title = ThemeLabel(theme::body(theme::kModeRowTitleSize, 700), theme::ink());
        title.stringValue = NS(r.title);
        NSTextField* en = ThemeLabel([NSFont systemFontOfSize:theme::kEyebrowSize weight:NSFontWeightMedium], theme::textMuted());
        en.stringValue = NS(r.titleEn + (r.current ? "  ·  いまのモード" : ""));
        NSStackView* names = [NSStackView stackViewWithViews:@[ title, en ]];
        names.orientation = NSUserInterfaceLayoutOrientationVertical;
        names.alignment = NSLayoutAttributeLeading;
        names.spacing = 3;
        [names setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSMutableArray* marks = [NSMutableArray array];
        for (const auto& m : r.marks) [marks addObject:Chip(NS(m.shortLabel), m.ok)];
        NSStackView* markRow = Row(marks);
        markRow.spacing = 4;
        NSStackView* line = Row(@[ _number, names, markRow ]);
        line.spacing = 18;
        line.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:line];
        [NSLayoutConstraint activateConstraints:@[
            [line.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:20], [line.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-20],
            [line.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
            [self.heightAnchor constraintGreaterThanOrEqualToConstant:theme::kModeRowHeight]
        ]];
        self.accessibilityLabel = NS(r.title + (r.ready ? "" : "（" + r.reason + "）"));
        [self paint];
    }
    return self;
}
- (void)setChosen:(BOOL)chosen {
    _chosen = chosen;
    [self paint];
}
- (void)paint {
    const BOOL lift = (self.chosen || _inside) && !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
    self.layer.backgroundColor = (self.chosen ? theme::panel(1) : _inside ? theme::panel(0.6) : NSColor.clearColor).CGColor;
    self.layer.shadowOpacity = self.chosen ? float(theme::kShadowOpacity) : 0;
    self.layer.sublayerTransform = CATransform3DMakeTranslation(lift ? theme::kHoverLift : 0, 0, 0);
    self.number.textColor = self.chosen ? theme::accent() : theme::textMuted();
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
    _inside = YES;
    [self paint];
}
- (void)mouseExited:(NSEvent*)event {
    (void)event;
    _inside = NO;
    [self paint];
}
- (void)mouseUp:(NSEvent*)event {
    (void)event;
    if (self.onPick) self.onPick();
}
@end

// Home's own ground (Home.dc.html; the user, 2026-10-26: the design's shapes, not the real window): the
// paper colour, a soft accent light, and the far, middle and near hills, the far and near ones with a
// red and a blue copy beside them. Opaque: the window behind does not show. The layers move apart by
// the eye (stepToward:), the near ones most; nothing here touches the Window's eye or drawing.
@interface MVHomeBackdrop : NSView
- (void)stepTowardX:(double)tx y:(double)ty aberration:(double)points;
- (void)holdStill;
@end
@implementation MVHomeBackdrop {
    CAGradientLayer* _glow;
    CAShapeLayer *_farR, *_farC, *_far, *_mid, *_nearR, *_nearC, *_near;
    double _cx, _cy, _ca;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.wantsLayer = YES;
        self.layer.backgroundColor = theme::paperBlue().CGColor;
        self.layer.masksToBounds = YES;
        NSDictionary* still = @{@"transform" : NSNull.null, @"path" : NSNull.null, @"position" : NSNull.null, @"bounds" : NSNull.null};
        _glow = [CAGradientLayer layer];
        _glow.type = kCAGradientLayerRadial;
        _glow.colors = @[ (id)theme::accent(0.5).CGColor, (id)theme::accent(0.38).CGColor, (id)theme::accent(0).CGColor ];
        _glow.locations = @[ @0, @0.45, @1 ];
        _glow.startPoint = CGPointMake(0.5, 0.5);
        _glow.endPoint = CGPointMake(1, 1);
        _glow.actions = still;
        [self.layer addSublayer:_glow];
        auto shape = [&](NSColor* colour, float opacity) {
            CAShapeLayer* s = [CAShapeLayer layer];
            s.fillColor = colour.CGColor;
            s.opacity = opacity;
            s.actions = still;
            [self.layer addSublayer:s];
            return s;
        };
        _farR = shape(theme::rgb(0xFF2D6F), 0.45);
        _farC = shape(theme::rgb(0x00B4FF), 0.45);
        _far = shape(theme::rgb(0xC3C8E6), 1);
        _mid = shape(theme::rgb(0x6A73DA), 1);
        _nearR = shape(theme::rgb(0xFF2D6F), 0.7);
        _nearC = shape(theme::rgb(0x00B4FF), 0.7);
        _near = shape(theme::rgb(0x121A8F), 1);
        _ca = 1.2;
    }
    return self;
}
- (BOOL)isFlipped {
    return YES; // the design's percentages run from the top
}
- (NSView*)hitTest:(NSPoint)point {
    (void)point;
    return nil; // the ground takes no clicks
}
// The design's polygons, in percent of a box 80 points larger than the view on every side.
static CGPathRef HillPath(NSRect box, std::initializer_list<CGFloat> percent) {
    CGMutablePathRef path = CGPathCreateMutable();
    bool first = true;
    for (auto it = percent.begin(); it + 1 < percent.end(); it += 2) {
        const CGPoint p = CGPointMake(NSMinX(box) + NSWidth(box) * it[0] / 100, NSMinY(box) + NSHeight(box) * it[1] / 100);
        if (first) CGPathMoveToPoint(path, nullptr, p.x, p.y);
        else CGPathAddLineToPoint(path, nullptr, p.x, p.y);
        first = false;
    }
    CGPathCloseSubpath(path);
    return path;
}
- (void)layout {
    [super layout];
    const NSRect b = self.bounds, box = NSInsetRect(b, -80, -80);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    // The light: 720 x 600 at the middle, a tenth down, softened by 80 points.
    _glow.frame = CGRectMake(NSMidX(b) - 300 - 80, NSHeight(b) * 0.1 - 80, 720 + 160, 600 + 160);
    CGPathRef far = HillPath(box, {0, 76, 16, 66, 32, 58, 50, 30, 68, 58, 84, 64, 100, 70, 100, 100, 0, 100});
    CGPathRef mid = HillPath(box, {0, 80, 22, 72, 45, 79, 70, 70, 100, 77, 100, 100, 0, 100});
    CGPathRef near = HillPath(box, {0, 91, 30, 85, 62, 89, 100, 83, 100, 100, 0, 100});
    for (CAShapeLayer* s in @[ _farR, _farC, _far ]) s.path = far;
    _mid.path = mid;
    for (CAShapeLayer* s in @[ _nearR, _nearC, _near ]) s.path = near;
    for (CAShapeLayer* s in @[ _farR, _farC, _far, _mid, _nearR, _nearC, _near ]) s.frame = b;
    CGPathRelease(far);
    CGPathRelease(mid);
    CGPathRelease(near);
    [CATransaction commit];
    [self place];
}
// The design's offsets: each layer x (cx, cy / 2) times its depth (-6 the light ... -64 the near hills),
// the copies a further ca (near) or 0.8 ca (far) to the side.
- (void)place {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    auto at = [&](CALayer* l, double m, double off) {
        l.affineTransform = CGAffineTransformMakeTranslation(_cx * m + off, _cy * m * 0.5);
    };
    at(_glow, -6, 0);
    at(_farR, -14, _ca * 0.8);
    at(_farC, -14, -_ca * 0.8);
    at(_far, -14, 0);
    at(_mid, -32, 0);
    at(_nearR, -64, _ca);
    at(_nearC, -64, -_ca);
    at(_near, -64, 0);
    [CATransaction commit];
}
- (void)stepTowardX:(double)tx y:(double)ty aberration:(double)points {
    _cx += (tx - _cx) * theme::kModePreviewEase;
    _cy += (ty - _cy) * theme::kModePreviewEase;
    _ca = points;
    [self place];
}
- (void)holdStill {
    _cx = _cy = 0;
    _ca = 1.2;
    [self place];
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
@property(nonatomic, strong) MVHomeBackdrop* homeBackdrop;
@property(nonatomic) double homeSwayT;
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
// The modes (ui-design-brief.md 4.5): the mode screen, the mode's controls, the phone.
@property(nonatomic, strong) NSArray* allScenes; // every mode's packs (/api/v1/scenes?all=1): the previews
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSImage*>* packThumbnails;
@property(nonatomic, strong) NSMutableSet<NSString*>* packThumbnailsAsked;
@property(nonatomic, strong) MVKeyPanel* modesPanel;
@property(nonatomic, strong) MVKeyView* modesRoot;
@property(nonatomic, strong) NSTextField* modeEyeLine;
@property(nonatomic, strong) NSTextField* modeCount;
@property(nonatomic, strong) NSStackView* modeList;
@property(nonatomic, strong) NSView* modePreview;
@property(nonatomic, strong) CALayer* modePreviewImage;
@property(nonatomic, strong) NSTextField* modePreviewChip;
@property(nonatomic, strong) NSTextField* modeTitle;
@property(nonatomic, strong) NSTextField* modeTitleEn;
@property(nonatomic, strong) NSTextField* modeDesc;
@property(nonatomic, strong) NSStackView* modeActionRow;
@property(nonatomic, strong) NSStackView* modeNeeds;
@property(nonatomic, copy) NSString* modeChosen;
@property(nonatomic, copy) NSString* modesSignature;
@property(nonatomic) BOOL modesFromHome; // Esc goes back to Home
@property(nonatomic, strong) NSTimer* modeSwayTimer;
@property(nonatomic) double modeSwayT;
@property(nonatomic) unsigned modeSwayTicks;
@property(nonatomic) NSPoint modePreviewShift;
@property(nonatomic, strong) MVModeButton* modeButton;
@property(nonatomic, strong) NSStackView* needsRow;
@property(nonatomic, copy) NSString* needsShown;
@property(nonatomic, strong) MVRoundButton* settingsButton;
@property(nonatomic, strong) MVOverlayPanel* settingsPanel;
@property(nonatomic, strong) NSStackView* settingsRows;
@property(nonatomic, strong) NSTextField* settingsTitle;
@property(nonatomic, copy) NSString* settingsSignature;
@property(nonatomic, strong) NSLayoutConstraint* settingsHeight;
@property(nonatomic, strong) MVOverlayPanel* phonePanel;
@property(nonatomic, strong) NSView* phoneDot;
@property(nonatomic, strong) NSTextField* phoneState;
@property(nonatomic, strong) NSTextField* phoneLine;
@property(nonatomic, strong) NSImageView* phoneQR;
@property(nonatomic, strong) NSTextField* phoneExpiry;
@property(nonatomic, strong) NSStackView* phoneButtons;
@property(nonatomic, copy) NSString* phoneSignature;
@property(nonatomic) BOOL phoneThenWindow; // opened after 始める: on to the window
@property(nonatomic) BOOL phoneClosing;
@property(nonatomic, copy) NSString* pairingText; // the pairing's QR text: shown, never logged nor kept
@property(nonatomic) NSTimeInterval pairingUntil;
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
        _allScenes = @[];
        _packThumbnails = [NSMutableDictionary dictionary];
        _packThumbnailsAsked = [NSMutableSet set];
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
    [self buildSettings];
    [self buildPhone];
    [self buildNotice];
    [self buildHome];  // Home and the mode screen over everything
    [self buildModes];
    __weak MVAppUI* weakSelf = self;
    [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskMouseMoved | NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown | NSEventMaskScrollWheel |
                                                  NSEventMaskLeftMouseDragged
                                          handler:^NSEvent*(NSEvent* event) {
                                              MVAppUI* s = weakSelf;
                                              if (s && s.display && (event.window == s.display || event.window == s.strip || event.window == s.topLeft || event.window == s.settingsPanel))
                                                  [s showStrip];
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
            if ([show containsString:@"modes"]) [self openModes:nil];
            if ([show containsString:@"settings"]) [self toggleSettings:nil];
            if ([show containsString:@"phone"]) [self showPhone:NO];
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
                if (self.modesPanel.shown) all[@"modes"] = self.modesPanel.contentView;
                if (self.settingsPanel.shown) all[@"settings"] = self.settingsPanel.contentView;
                if (self.phonePanel.shown && !self.pairingText.length) all[@"phone"] = self.phonePanel.contentView; // never a pairing code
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
    // Esc closes the phone's card or the mode's settings (else the presenter quits, as before).
    if (event.keyCode == 53) {
        if (self.phonePanel.shown) {
            if (self.phoneThenWindow) [self phoneToWindow];
            else [self hidePhone];
            return YES;
        }
        if (self.settingsPanel.shown) {
            [self toggleSettings:nil];
            return YES;
        }
        return NO;
    }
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
        !NSPointInRect(NSEvent.mouseLocation, self.strip.frame) && !NSPointInRect(NSEvent.mouseLocation, self.topLeft.frame) && !self.settingsPanel.shown)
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
    if (self.modesPanel.shown) [self renderModes];
    if (self.settingsPanel.shown) [self renderSettings];
    if (self.phonePanel.shown) [self renderPhone];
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
    self.settingsButton = RoundButton(@"slider.horizontal.3", theme::kStripIcon, @"モードの設定", self, @selector(toggleSettings:));
    NSView* divider = Divider();
    self.mediaDivider = Divider();
    self.stripRow = Row(@[ previous, centre, next, divider, self.playButton, self.volumeGroup, self.mediaDivider, self.trackButton, library, self.settingsButton ]);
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
    } else if (Str(Dict(s[@"experience"])[@"title"]).length && counter.length)
        counter = [NSString stringWithFormat:@"%@ · %@", Str(Dict(s[@"experience"])[@"title"]), counter];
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
    if (self.stripShown || !self.display.isVisible || self.homePanel.shown || self.modesPanel.shown || self.phonePanel.shown) return;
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
    self.settingsPanel.ignoresMouseEvents = YES; // the mode's settings go with the strip
    [self.settingsPanel show:NO];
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
    // The mode button beside the logo (ModeShell.dc.html): the modes to switch to at once.
    self.modeButton = [MVModeButton buttonWithTitle:@"" target:self action:@selector(modeMenu:)];
    self.modeButton.bordered = NO;
    self.modeButton.wantsLayer = YES;
    self.modeButton.layer.backgroundColor = theme::panel(0.92).CGColor;
    self.modeButton.layer.cornerRadius = theme::kModeButtonHeight / 2;
    Relabel(self.modeButton, @"モードを切り替える");
    self.modeButton.hidden = YES;
    NSStackView* brand = Row(@[ self.logo, self.modeButton ]);
    brand.spacing = 16;
    NSStackView* topLeft = [NSStackView stackViewWithViews:@[ brand, self.sceneLine ]];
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
    self.needsRow = Row(@[]); // the mode's other needs (the screens), before the eye's state
    self.needsRow.spacing = theme::kButtonGap;
    NSStackView* topRight = Row(@[ self.needsRow, self.trackDot, self.trackLabel ]);
    topRight.spacing = theme::kCornerDotGap;
    [topRight setCustomSpacing:14 afterView:self.needsRow];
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
    // The stereo mode's eye is the phone (SPEC 2.4): its connection instead of the face's.
    NSDictionary* experience = Dict(s[@"experience"]);
    const madoverse::ModeMachine machine = [self machine];
    if ([Str(experience[@"eye_source"]) isEqualToString:@"phone"]) {
        const madoverse::PhoneWords w = madoverse::phoneWords(machine);
        text = [@"スマートフォン · " stringByAppendingString:NS(w.state)];
        dot = w.ready                                            ? theme::accent()
              : machine.phoneKnown && !machine.phoneConfigured ? theme::problemDot()
              : machine.phoneListening                         ? theme::accent(0.45)
                                                               : theme::dotOff();
    }
    SetSceneText(self.trackLabel, text, muted, dark);
    self.trackDot.layer.backgroundColor = dot.CGColor;
    // The mode: its number and name on the button, its other needs as chips (ModeShell.dc.html).
    const auto rows = madoverse::modeRows([self modeInfos], machine);
    const madoverse::ModeRow* current = [self row:rows forMode:Str(experience[@"mode"])];
    self.modeButton.hidden = current == nullptr;
    if (current) {
        NSMutableAttributedString* title = [[NSMutableAttributedString alloc]
            initWithString:[NSString stringWithFormat:@"%@  ", NS(current->number)]
                attributes:@{NSFontAttributeName : theme::mono(theme::kLabelSize), NSForegroundColorAttributeName : theme::accent()}];
        [title appendAttributedString:[[NSAttributedString alloc] initWithString:NS(current->title)
                                                                      attributes:@{NSFontAttributeName : theme::body(theme::kMenuTextSize, 600),
                                                                                   NSForegroundColorAttributeName : theme::ink()}]];
        [title appendAttributedString:[[NSAttributedString alloc]
                                          initWithString:Bool(experience[@"switching"]) ? @"  · 切替中…" : @"  ⌄"
                                              attributes:@{NSFontAttributeName : theme::body(theme::kMenuTextSize), NSForegroundColorAttributeName : theme::textMuted()}]];
        if (![title isEqualToAttributedString:self.modeButton.attributedTitle]) {
            self.modeButton.attributedTitle = title;
            [self.modeButton invalidateIntrinsicContentSize];
        }
    }
    NSMutableString* needsShown = [NSMutableString string];
    if (current)
        for (const auto& n : current->needs)
            if (n.key != "eye") [needsShown appendFormat:@"%@%@%d|", NS(n.label), NS(n.state), n.ok];
    if (![needsShown isEqualToString:self.needsShown ?: @""]) {
        self.needsShown = needsShown;
        ClearStack(self.needsRow);
        if (current)
            for (const auto& n : current->needs)
                if (n.key != "eye") [self.needsRow addArrangedSubview:NeedChip(n, YES)];
    }
    self.needsRow.hidden = !self.needsRow.arrangedSubviews.count;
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
    const BOOL phoneEye = [Str(Dict(s[@"experience"])[@"eye_source"]) isEqualToString:@"phone"];
    const BOOL lost = camera && enabled && ![state isEqualToString:@"tracking"] && !aligning && !phoneEye;
    const madoverse::ModeMachine machine = [self machine];
    const BOOL phoneAway = phoneEye && machine.phoneConfigured && !machine.phoneConnected; // the island waits for the phone
    const BOOL visible = self.display.isVisible;
    const BOOL all = visible && self.stripShown;
    self.topLeft.ignoresMouseEvents = !all; // the mode button
    [self.topLeft show:all];
    [self.bottomLeft show:all];
    [self.bottomRight show:all && (self.motionText.length || self.soundText.length)];
    [self.topRight show:visible && (self.stripShown || lost || phoneAway)];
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
    // While these words show, the Window leaves them out of the camera's picture (4.3b).
    madoverse::setAlignmentWordsByApp(show);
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
    root.layer.backgroundColor = theme::paperBlue().CGColor;
    // Its own ground, opaque (the user, 2026-10-26): the design's shapes, not the window behind.
    self.homeBackdrop = [[MVHomeBackdrop alloc] initWithFrame:NSZeroRect];
    self.homeBackdrop.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:self.homeBackdrop];
    [NSLayoutConstraint activateConstraints:@[
        [self.homeBackdrop.leadingAnchor constraintEqualToAnchor:root.leadingAnchor], [self.homeBackdrop.trailingAnchor constraintEqualToAnchor:root.trailingAnchor],
        [self.homeBackdrop.topAnchor constraintEqualToAnchor:root.topAnchor], [self.homeBackdrop.bottomAnchor constraintEqualToAnchor:root.bottomAnchor]
    ]];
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
    } items[] = {{@"窓をひらく", @"モードを選んで始める", @"↵"},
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
    self.homePanel = [self keyPanelWithContent:root];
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
    const BOOL dark = NO; // Home's own light ground, whatever the scene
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
    // The foot lies on the near hills: light words (Home.dc.html).
    self.homeSceneHead.stringValue = @"いまの風景";
    self.homeSceneHead.textColor = theme::rgb(0xDADCF2);
    self.homeScene.textColor = NSColor.whiteColor;
    self.homeScene.stringValue = scene ? [NSString stringWithFormat:@"%@%@", pos.index ? [NSString stringWithFormat:@"#%02d ", pos.index] : @"", SceneTitle(scene)] : @"";
    const BOOL studio = Bool(Dict(s[@"studio"])[@"available"]);
    self.homeStates.stringValue = [NSString stringWithFormat:@"Window %@    Studio %@    esc 閉じる", s ? @"●" : @"○", studio ? @"●" : @"○"];
    self.homeStates.textColor = theme::rgb(0xDADCF2);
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
    case 0: // 窓をひらく: the mode screen (4.5); 始める goes on by the mode's eye (startMode)
        self.modesFromHome = YES;
        self.modeChosen = nil;
        [self showModes];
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

#pragma mark the modes (ui-design-brief.md 4.5; SPEC 2.4, 6.9, 14.1)

// The modes from the status's experience.modes, whatever their number (the Window decides which can
// be chosen and why not; nothing is decided here).
- (std::vector<madoverse::ModeInfo>)modeInfos {
    std::vector<madoverse::ModeInfo> out;
    for (id raw in Arr(Dict(self.status[@"experience"])[@"modes"])) {
        NSDictionary* m = Dict(raw);
        if (!m) continue;
        madoverse::ModeInfo info;
        info.id = Utf8(Str(m[@"id"]));
        info.title = Utf8(Str(m[@"title"]));
        info.titleEn = Utf8(Str(m[@"title_en"]));
        info.description = Utf8(Str(m[@"description"]));
        info.eyeSource = Utf8(Str(m[@"eye_source"]).length ? Str(m[@"eye_source"]) : @"face");
        info.current = Bool(m[@"current"]);
        info.available = Bool(m[@"available"]);
        info.reasonCode = Utf8(Str(m[@"reason_code"]));
        info.reason = Utf8(Str(m[@"reason"]));
        info.surfacesRequired = int(Num(m[@"surfaces_required"], 1));
        info.surfaces = int(Num(m[@"surfaces"], 0));
        out.push_back(info);
    }
    return out;
}
- (madoverse::ModeMachine)machine {
    NSDictionary* s = self.status;
    madoverse::ModeMachine m;
    m.tracking = Bool(Dict(s[@"tracking"])[@"enabled"]);
    m.camera = [Str(s[@"mode"]) isEqualToString:@"camera"];
    m.faceFound = [Str(Dict(s[@"eye"])[@"state"]) isEqualToString:@"tracking"];
    NSDictionary* phone = Dict(Dict(s[@"experience"])[@"phone"]); // null outside the stereo mode
    m.phoneKnown = phone != nil;
    m.phoneConfigured = Bool(phone[@"configured"]);
    m.phoneListening = Bool(phone[@"listening"]);
    m.phoneConnected = Bool(phone[@"connected"]);
    m.phoneDevices = int(Num(phone[@"devices"], 0));
    return m;
}
- (const madoverse::ModeRow*)row:(const std::vector<madoverse::ModeRow>&)rows forMode:(NSString*)modeId {
    for (const auto& r : rows)
        if ([NS(r.id) isEqualToString:modeId ?: @""]) return &r;
    return nullptr;
}
- (NSString*)eyeOfMode:(NSString*)modeId {
    for (id raw in Arr(Dict(self.status[@"experience"])[@"modes"]))
        if ([Str(Dict(raw)[@"id"]) isEqualToString:modeId]) return Str(Dict(raw)[@"eye_source"]);
    return @"face";
}
- (NSString*)titleOfMode:(NSString*)modeId {
    for (id raw in Arr(Dict(self.status[@"experience"])[@"modes"]))
        if ([Str(Dict(raw)[@"id"]) isEqualToString:modeId]) return Str(Dict(raw)[@"title"]);
    return modeId;
}
// The first readable pack of a mode in the library order (every mode's: /api/v1/scenes?all=1).
- (NSDictionary*)firstPackOfMode:(NSString*)modeId {
    for (id raw in self.allScenes)
        if ([Str(Dict(raw)[@"experience"]) isEqualToString:modeId] && !Str(Dict(raw)[@"problem"]).length && !Bool(Dict(raw)[@"builtin"])) return Dict(raw);
    return nil;
}
- (void)refreshAllScenes {
    if (!self.api.ready) return;
    __weak MVAppUI* weakSelf = self;
    [self.api get:@"/api/v1/scenes?all=1"
             done:^(NSInteger status, id json, NSData* data) {
                 (void)data;
                 MVAppUI* s = weakSelf;
                 if (status != 200 || !Dict(json)) return;
                 s.allScenes = Arr(json[@"scenes"]);
                 s.modesSignature = nil;
                 [s renderModes];
             }];
}

- (void)buildModes {
    MVKeyView* root = [[MVKeyView alloc] init];
    root.wantsLayer = YES;
    root.layer.backgroundColor = theme::paperBlue().CGColor;
    // The blue light behind the panel (the design's blurred blob): a radial gradient.
    CAGradientLayer* glow = [CAGradientLayer layer];
    glow.type = kCAGradientLayerRadial;
    glow.colors = @[ (id)theme::accent(0.26).CGColor, (id)theme::accent(0).CGColor ];
    glow.startPoint = CGPointMake(0.5, 0.5);
    glow.endPoint = CGPointMake(1, 1);
    glow.frame = CGRectMake(860, 80, 760, 640);
    [root.layer addSublayer:glow];
    __weak MVAppUI* weakSelf = self;
    root.onKey = ^BOOL(NSEvent* e) {
        return [weakSelf modesKey:e];
    };
    self.modesRoot = root;
    NSTextField* logo = [NSTextField labelWithAttributedString:theme::displayText(@"Madoverse", theme::kLogoSize, theme::ink())];
    self.modeEyeLine = ThemeLabel(theme::mono(theme::kLabelSize), theme::rgb(0x3E3E4A));
    self.modeCount = ThemeLabel(theme::mono(theme::kEyebrowSize), theme::sceneMuted(false));
    NSTextField* heading = [NSTextField labelWithAttributedString:theme::displayText(@"Choose\na view.", theme::kHeadingSize, theme::ink(), theme::kModesHeadingTrackingEm)];
    heading.maximumNumberOfLines = 2;
    NSStackView* head = [NSStackView stackViewWithViews:@[ self.modeCount, heading ]];
    head.orientation = NSUserInterfaceLayoutOrientationVertical;
    head.alignment = NSLayoutAttributeLeading;
    head.spacing = 14;
    // The list, as long as the modes are many (it scrolls).
    NSStackView* list = nil;
    NSScrollView* listScroll = ScrollingStack(&list);
    list.edgeInsets = NSEdgeInsetsMake(12, 12, 12, 12);
    list.spacing = theme::kModeRowGap;
    self.modeList = list;
    // The panel: the preview, the name with 始める or the reason and its way out, the words, the needs.
    self.modePreview = [[NSView alloc] init];
    self.modePreview.wantsLayer = YES;
    self.modePreview.layer.cornerRadius = 16;
    self.modePreview.layer.masksToBounds = YES;
    self.modePreview.layer.backgroundColor = theme::paperBlue().CGColor;
    self.modePreviewImage = [CALayer layer];
    self.modePreviewImage.contentsGravity = kCAGravityResizeAspectFill;
    self.modePreviewImage.actions = @{@"position" : NSNull.null, @"bounds" : NSNull.null, @"contents" : NSNull.null};
    [self.modePreview.layer addSublayer:self.modePreviewImage];
    self.modePreviewChip = ThemeLabel(theme::mono(theme::kLabelSize), theme::ink());
    self.modePreviewChip.wantsLayer = YES;
    self.modePreviewChip.layer.backgroundColor = theme::panel(0.92).CGColor;
    self.modePreviewChip.layer.cornerRadius = 12;
    self.modePreviewChip.alignment = NSTextAlignmentCenter;
    self.modePreviewChip.translatesAutoresizingMaskIntoConstraints = NO;
    [self.modePreview addSubview:self.modePreviewChip];
    [NSLayoutConstraint activateConstraints:@[
        [self.modePreviewChip.leadingAnchor constraintEqualToAnchor:self.modePreview.leadingAnchor constant:16],
        [self.modePreviewChip.topAnchor constraintEqualToAnchor:self.modePreview.topAnchor constant:14],
        [self.modePreviewChip.heightAnchor constraintEqualToConstant:24]
    ]];
    self.modeTitle = ThemeLabel(theme::body(theme::kModeTitleSize, 700), theme::ink());
    self.modeTitleEn = ThemeLabel([NSFont systemFontOfSize:theme::kLeadSize weight:NSFontWeightMedium], theme::textMuted());
    NSStackView* names = [NSStackView stackViewWithViews:@[ self.modeTitle, self.modeTitleEn ]];
    names.orientation = NSUserInterfaceLayoutOrientationVertical;
    names.alignment = NSLayoutAttributeLeading;
    names.spacing = 6;
    [names setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    self.modeActionRow = Row(@[]);
    NSStackView* nameRow = Row(@[ names, self.modeActionRow ]);
    nameRow.alignment = NSLayoutAttributeBottom;
    self.modeDesc = Wrapping(@"", 600);
    self.modeDesc.font = theme::body(theme::kLeadSize);
    self.modeDesc.textColor = theme::textSecondary();
    self.modeNeeds = Row(@[]);
    self.modeNeeds.spacing = theme::kButtonGap;
    NSTextField* needsHead = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    needsHead.stringValue = @"必要なもの — このMacの状態";
    NSView* rule = [[NSView alloc] init];
    rule.wantsLayer = YES;
    rule.layer.backgroundColor = theme::hairline().CGColor;
    [rule.heightAnchor constraintEqualToConstant:1].active = YES;
    NSStackView* card = [NSStackView stackViewWithViews:@[ self.modePreview, nameRow, self.modeDesc, rule, needsHead, self.modeNeeds ]];
    card.orientation = NSUserInterfaceLayoutOrientationVertical;
    card.alignment = NSLayoutAttributeLeading;
    card.spacing = 22;
    card.edgeInsets = NSEdgeInsetsMake(20, 20, 20, 20);
    [card setCustomSpacing:10 afterView:needsHead];
    [card setCustomSpacing:14 afterView:self.modeDesc];
    card.wantsLayer = YES;
    card.layer.backgroundColor = theme::panel(1).CGColor;
    card.layer.cornerRadius = theme::kRadiusPanelLarge;
    card.layer.shadowColor = theme::shadow().CGColor;
    card.layer.shadowOpacity = float(theme::kShadowOpacity);
    card.layer.shadowRadius = 45;
    card.layer.shadowOffset = CGSizeMake(0, -20);
    for (NSView* v in @[ self.modePreview, nameRow, self.modeDesc, rule ]) [v.widthAnchor constraintEqualToAnchor:card.widthAnchor constant:-40].active = YES;
    // The foot: the keys, the library, Home.
    NSTextField* keys = ThemeLabel(theme::mono(theme::kLabelSize), theme::sceneMuted(false));
    keys.stringValue = @"↑ ↓ 選ぶ · ↵ 始める · esc 戻る";
    NSButton* library = [NSButton buttonWithTitle:@"ライブラリ" target:nil action:nil];
    NSButton* home = [NSButton buttonWithTitle:@"メインメニューへ" target:nil action:nil];
    for (NSButton* b in @[ library, home ]) {
        b.bordered = NO;
        b.attributedTitle = [[NSAttributedString alloc] initWithString:b.title
                                                            attributes:@{NSFontAttributeName : theme::mono(theme::kLabelSize), NSForegroundColorAttributeName : theme::sceneMuted(false)}];
    }
    OnAction(library, ^{
        [weakSelf hideModes];
        [weakSelf showLibrary:0];
    });
    OnAction(home, ^{
        [weakSelf hideModes];
        [weakSelf showHome];
    });
    NSStackView* links = Row(@[ library, home ]);
    links.spacing = 22;
    for (NSView* v in @[ logo, self.modeEyeLine, head, listScroll, card, keys, links ]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [root addSubview:v];
    }
    const CGFloat side = theme::kModesSide;
    [NSLayoutConstraint activateConstraints:@[
        [logo.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:side], [logo.topAnchor constraintEqualToAnchor:root.topAnchor constant:40],
        [self.modeEyeLine.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-side], [self.modeEyeLine.centerYAnchor constraintEqualToAnchor:logo.centerYAnchor],
        [head.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:side], [head.topAnchor constraintEqualToAnchor:root.topAnchor constant:116],
        [listScroll.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:side - 12], [listScroll.topAnchor constraintEqualToAnchor:head.bottomAnchor constant:28],
        [listScroll.widthAnchor constraintEqualToConstant:theme::kModeListWidth], [listScroll.bottomAnchor constraintEqualToAnchor:keys.topAnchor constant:-20],
        [card.leadingAnchor constraintEqualToAnchor:listScroll.trailingAnchor constant:side], [card.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-side],
        [card.topAnchor constraintEqualToAnchor:root.topAnchor constant:116], [card.bottomAnchor constraintLessThanOrEqualToAnchor:keys.topAnchor constant:-20],
        [self.modePreview.heightAnchor constraintEqualToAnchor:card.widthAnchor multiplier:0.56],
        [keys.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:side], [keys.bottomAnchor constraintEqualToAnchor:root.bottomAnchor constant:-34],
        [links.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-side], [links.centerYAnchor constraintEqualToAnchor:keys.centerYAnchor],
    ]];
    self.modesPanel = [self keyPanelWithContent:root];
}
// A full-screen panel over the display that takes the keyboard (the mode screen).
- (MVKeyPanel*)keyPanelWithContent:(NSView*)root {
    MVKeyPanel* panel = [[MVKeyPanel alloc] initWithContentRect:NSMakeRect(0, 0, 400, 300)
                                                      styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                        backing:NSBackingStoreBuffered
                                                          defer:NO];
    panel.opaque = NO;
    panel.backgroundColor = NSColor.clearColor;
    panel.hasShadow = NO;
    panel.alphaValue = 0;
    panel.ignoresMouseEvents = YES;
    panel.releasedWhenClosed = NO;
    panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    panel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    panel.contentView = root;
    panel.level = self.display.level;
    [self.display addChildWindow:panel ordered:NSWindowAbove];
    return panel;
}

- (void)showModes {
    if (!self.display.isVisible) [self toggleDisplay:nil];
    self.modesSignature = nil;
    NSString* current = Str(Dict(self.status[@"experience"])[@"mode"]);
    if (!self.modeChosen.length) self.modeChosen = current;
    [self hideStrip];
    [self hideHome];
    [self hidePhone];
    [self.modesPanel setFrame:self.display.frame display:NO];
    [self renderModes];
    self.modesPanel.ignoresMouseEvents = NO;
    [self.modesPanel show:YES];
    [self.modesPanel makeKeyAndOrderFront:nil];
    [self.modesPanel makeFirstResponder:self.modesRoot];
    [self setCursorVisible:YES];
    if (!self.modeSwayTimer) {
        self.modeSwayTimer = [NSTimer timerWithTimeInterval:theme::kAberrationStepS target:self selector:@selector(stepModePreview) userInfo:nil repeats:YES];
        [NSRunLoop.mainRunLoop addTimer:self.modeSwayTimer forMode:NSRunLoopCommonModes];
    }
    [self refreshAllScenes];
}
- (void)hideModes {
    if (!self.modesPanel.shown) return;
    self.modesPanel.ignoresMouseEvents = YES;
    [self.modesPanel show:NO];
    [self.modeSwayTimer invalidate];
    self.modeSwayTimer = nil;
    [self.display makeKeyAndOrderFront:nil];
    if (!self.library.window.isVisible && !self.stripShown && !self.homePanel.shown) [self setCursorVisible:NO];
}

// The list and the panel; rebuilt when the modes, the chosen one or what this Mac has change.
- (void)renderModes {
    if (!self.modesPanel) return;
    const auto rows = madoverse::modeRows([self modeInfos], [self machine]);
    if (!self.modeChosen.length && !rows.empty()) self.modeChosen = NS(rows.front().id);
    const BOOL switching = Bool(Dict(self.status[@"experience"])[@"switching"]);
    NSMutableString* signature = [NSMutableString stringWithFormat:@"%@|%d", self.modeChosen ?: @"", switching];
    for (const auto& r : rows) {
        [signature appendFormat:@"|%@%d%d%@", NS(r.id), r.ready, r.current, NS(r.reason)];
        for (const auto& n : r.needs) [signature appendFormat:@"%d%@", n.ok, NS(n.state)];
    }
    NSDictionary* first = [self firstPackOfMode:self.modeChosen];
    [signature appendFormat:@"|%@%d", first ? SceneKey(first) : @"", first && self.packThumbnails[SceneKey(first)] != nil];
    // The eye line changes often: outside the signature.
    NSArray* eye = Arr(Dict(self.status[@"eye"])[@"render_eye_world_m"]);
    const BOOL following = [Str(Dict(self.status[@"eye"])[@"state"]) isEqualToString:@"tracking"];
    self.modeEyeLine.stringValue = eye.count == 3 ? [NSString stringWithFormat:@"%@ · eye x %+.0f / y %+.0f mm", following ? @"顔を追跡中" : @"基準の眼",
                                                                                 1000 * Num(eye[0], 0), 1000 * Num(eye[1], 0)]
                                                  : @"";
    if ([signature isEqualToString:self.modesSignature ?: @""]) return;
    self.modesSignature = signature;
    self.modeCount.stringValue = rows.empty() ? @"Modes — 読み込み中…" : [NSString stringWithFormat:@"Modes — %02lu 種類", (unsigned long)rows.size()];
    ClearStack(self.modeList);
    __weak MVAppUI* weakSelf = self;
    for (const auto& r : rows) {
        MVModeRowView* view = [[MVModeRowView alloc] initWithRow:r];
        NSString* modeId = NS(r.id);
        view.chosen = [modeId isEqualToString:self.modeChosen];
        view.onPick = ^{
            weakSelf.modeChosen = modeId;
            [weakSelf renderModes];
        };
        [self.modeList addArrangedSubview:view];
        [view.widthAnchor constraintEqualToAnchor:self.modeList.widthAnchor constant:-24].active = YES;
    }
    const madoverse::ModeRow* r = [self row:rows forMode:self.modeChosen];
    if (!r) return;
    self.modeTitle.stringValue = NS(r->title);
    self.modeTitleEn.stringValue = NS(r->titleEn);
    NSMutableParagraphStyle* lines = [[NSMutableParagraphStyle alloc] init];
    lines.lineSpacing = 5;
    self.modeDesc.attributedStringValue = [[NSAttributedString alloc]
        initWithString:NS(r->description)
            attributes:@{NSFontAttributeName : theme::body(theme::kLeadSize), NSForegroundColorAttributeName : theme::textSecondary(), NSParagraphStyleAttributeName : lines}];
    self.modePreviewChip.stringValue = [NSString stringWithFormat:@"  %@ · %@  ", NS(r->number), first ? SceneTitle(first) : @"プレビュー"];
    NSImage* image = first ? self.packThumbnails[SceneKey(first)] : nil;
    if (first && !image) [self fetchPackThumbnail:first];
    self.modePreviewImage.contents = LayerImage(image ?: SceneImage(nil, NSMakeSize(480, 300), 0));
    [self layoutModePreview];
    ClearStack(self.modeNeeds);
    for (const auto& n : r->needs) [self.modeNeeds addArrangedSubview:NeedChip(n, NO)];
    ClearStack(self.modeActionRow);
    if (switching) {
        NSTextField* busy = ThemeLabel(theme::body(theme::kTabTextSize), theme::textMuted());
        busy.stringValue = @"切り替えています…";
        [self.modeActionRow addArrangedSubview:busy];
    } else if (r->ready) {
        NSString* modeId = self.modeChosen;
        [self.modeActionRow addArrangedSubview:Pill(r->current ? @"このモードで始める  ↵" : @"始める  ↵", MVPillPrimary, ^{
                                [weakSelf startMode:modeId];
                            })];
    } else {
        // Not a grey button: why, and the way out when the app has one now.
        NSTextField* why = Wrapping(NS(r->reason), 320);
        why.font = theme::body(theme::kTabTextSize);
        why.textColor = theme::problemText();
        why.alignment = NSTextAlignmentRight;
        NSMutableArray* views = [NSMutableArray arrayWithObject:why];
        const madoverse::ModeWay way = r->way;
        if (way != madoverse::ModeWay::none)
            [views addObject:Pill(NS(madoverse::modeWayLabel(way)), MVPillOutline, ^{
                       [weakSelf takeWay:way];
                   })];
        NSStackView* col = [NSStackView stackViewWithViews:views];
        col.orientation = NSUserInterfaceLayoutOrientationVertical;
        col.alignment = NSLayoutAttributeTrailing;
        col.spacing = theme::kButtonGap;
        [self.modeActionRow addArrangedSubview:col];
    }
}
// The way out of a reason (madoverse::modeWayOut): the screens in the settings page, the Displays settings.
- (void)takeWay:(madoverse::ModeWay)way {
    switch (way) {
    case madoverse::ModeWay::screens:
        [self hideModes];
        [self openControlPage:nil];
        break;
    case madoverse::ModeWay::displays:
        [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:@"x-apple.systempreferences:com.apple.Displays-Settings.extension"]];
        break;
    case madoverse::ModeWay::phonePairing:
        [self hideModes];
        [self showPhone:NO];
        [self startPairing];
        break;
    case madoverse::ModeWay::none: break;
    }
}
- (void)fetchPackThumbnail:(NSDictionary*)scene {
    NSString* key = SceneKey(scene);
    if (self.packThumbnails[key] || [self.packThumbnailsAsked containsObject:key]) return;
    [self.packThumbnailsAsked addObject:key];
    NSString* path = [NSString stringWithFormat:@"/api/v1/scenes/thumbnail?pack_id=%@&version=%@", Query(Str(scene[@"pack_id"])), Query(Str(scene[@"version"]))];
    __weak MVAppUI* weakSelf = self;
    [self.api get:path
             done:^(NSInteger status, id json, NSData* data) {
                 (void)json;
                 MVAppUI* s = weakSelf;
                 if (status == 200 && data.length) {
                     NSImage* image = [[NSImage alloc] initWithData:data];
                     if (image) s.packThumbnails[key] = image;
                     [s renderModes];
                 } else if (status == 202) // being rendered: ask again in a moment
                     dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(1.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                         [s.packThumbnailsAsked removeObject:key];
                         if (s.modesPanel.shown) [s fetchPackThumbnail:scene];
                     });
             }];
}
// The preview moves a little with the real eye; with tracking off or no face, a slow sway of its own
// (D4, the default), never with reduced motion (ui-design-brief.md 2, 3.3). The window's eye is never touched.
- (void)layoutModePreview {
    const CGRect b = self.modePreview.layer.bounds;
    const CGFloat room = theme::kModePreviewRoom;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    self.modePreviewImage.bounds = CGRectMake(0, 0, b.size.width + 2 * room, b.size.height + 2 * room);
    self.modePreviewImage.position = CGPointMake(CGRectGetMidX(b) + self.modePreviewShift.x, CGRectGetMidY(b) + self.modePreviewShift.y);
    [CATransaction commit];
}
- (void)stepModePreview {
    self.modeSwayT += theme::kAberrationStepS;
    if (self.modeSwayTicks++ % 3 == 0) [self refreshStatus];
    NSPoint target = NSZeroPoint;
    const BOOL following = Bool(Dict(self.status[@"tracking"])[@"enabled"]) && [Str(Dict(self.status[@"eye"])[@"state"]) isEqualToString:@"tracking"];
    if (NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) target = NSZeroPoint;
    else if (following) {
        NSArray* eye = Arr(Dict(self.status[@"eye"])[@"render_eye_world_m"]);
        if (eye.count == 3) target = NSMakePoint(-Num(eye[0], 0) * theme::kModePreviewPtPerM, Num(eye[1], 0) * theme::kModePreviewPtPerM);
    } else {
        const double t = self.modeSwayT;
        target = NSMakePoint(0.3 * std::sin(t * 0.63) + 0.16 * std::sin(t * 1.71 + 1.3), 0.2 * std::sin(t * 0.47 + 2.0) + 0.1 * std::sin(t * 1.33 + 0.7));
        target.x *= theme::kModePreviewRoom;
        target.y *= theme::kModePreviewRoom;
    }
    const CGFloat room = theme::kModePreviewRoom;
    target.x = std::max(-room, std::min(room, target.x));
    target.y = std::max(-room, std::min(room, target.y));
    NSPoint p = self.modePreviewShift;
    p.x += (target.x - p.x) * theme::kModePreviewEase;
    p.y += (target.y - p.y) * theme::kModePreviewEase;
    self.modePreviewShift = p;
    [self layoutModePreview];
}

- (BOOL)modesKey:(NSEvent*)e {
    const auto rows = madoverse::modeRows([self modeInfos], [self machine]);
    if (e.keyCode == 53) { // esc: back where it was called from
        [self hideModes];
        if (self.modesFromHome) [self showHome];
        return YES;
    }
    if (rows.empty()) return NO;
    NSInteger at = 0;
    for (size_t i = 0; i < rows.size(); ++i)
        if ([NS(rows[i].id) isEqualToString:self.modeChosen]) at = NSInteger(i);
    switch (e.keyCode) {
    case 126: // up
        self.modeChosen = NS(rows[size_t(std::max<NSInteger>(0, at - 1))].id);
        [self renderModes];
        return YES;
    case 125: // down
        self.modeChosen = NS(rows[size_t(std::min<NSInteger>(NSInteger(rows.size()) - 1, at + 1))].id);
        [self renderModes];
        return YES;
    case 36:
    case 76: // return
        if (rows[size_t(at)].ready) [self startMode:self.modeChosen];
        return YES;
    }
    return NO;
}

// 始める: POST /api/v1/experience (202 switching, 200 the current one; 409 with the reason), then by
// the mode's eye (madoverse::startStep): the face aligns once a run, the phone shows its connection.
- (void)startMode:(NSString*)modeId {
    NSString* eye = [self eyeOfMode:modeId];
    __weak MVAppUI* weakSelf = self;
    [self.api post:@"/api/v1/experience"
              body:@{@"mode" : modeId}
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  MVAppUI* s = weakSelf;
                  if (status != 200 && status != 202) {
                      NSString* reason = Str(Dict(json)[@"reason"]);
                      [s notice:reason.length ? reason : [@"始められませんでした：" stringByAppendingString:Failure(status, json)]];
                      s.modesSignature = nil;
                      [s refreshStatus];
                      return;
                  }
                  [s hideModes];
                  [s notice:[NSString stringWithFormat:@"「%@」で始めます", [s titleOfMode:modeId]]];
                  [s afterStart:eye];
                  [s refreshStatus];
              }];
}
- (void)afterStart:(NSString*)eye {
    NSDictionary* a = Dict(self.status[@"alignment"]);
    const BOOL usable = Bool(a[@"enabled"]) && [Str(self.status[@"mode"]) isEqualToString:@"camera"];
    switch (madoverse::startStep(Utf8(eye), usable, self.alignedThisRun)) {
    case madoverse::StartStep::align: [self alignThenWindow]; break;
    case madoverse::StartStep::window: [self showStrip]; break;
    case madoverse::StartStep::phone: [self showPhone:YES]; break;
    }
}

#pragma mark the phone (the stereo mode's eye; SPEC 2.4, 13.6)

// A floating card at the middle: the phone's connection now (madoverse::phoneWords), the pairing's
// QR code when one is asked for (POST /api/v1/phone/pairing; the code is shown, never logged), and on
// to the window. Opened after 始める in the stereo mode, or from the settings panel.
- (void)buildPhone {
    NSTextField* eyebrow = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    eyebrow.stringValue = @"立体視モード — スマートフォン";
    NSTextField* heading = [NSTextField labelWithAttributedString:theme::displayText(@"Your phone\nis the eye.", 56, theme::ink(), theme::kModesHeadingTrackingEm)];
    heading.maximumNumberOfLines = 2;
    self.phoneDot = [[NSView alloc] init];
    self.phoneDot.wantsLayer = YES;
    self.phoneDot.layer.cornerRadius = theme::kCornerDot / 2;
    [self.phoneDot.widthAnchor constraintEqualToConstant:theme::kCornerDot].active = YES;
    [self.phoneDot.heightAnchor constraintEqualToConstant:theme::kCornerDot].active = YES;
    self.phoneState = ThemeLabel(theme::body(theme::kLeadSize, 700), theme::ink());
    NSStackView* stateRow = Row(@[ self.phoneDot, self.phoneState ]);
    stateRow.spacing = theme::kButtonGap;
    self.phoneLine = Wrapping(@"", 420);
    self.phoneLine.font = theme::body(theme::kLeadSize);
    self.phoneLine.textColor = theme::textSecondary();
    self.phoneQR = [[NSImageView alloc] init];
    self.phoneQR.imageScaling = NSImageScaleNone;
    self.phoneQR.wantsLayer = YES;
    self.phoneQR.layer.backgroundColor = NSColor.whiteColor.CGColor;
    self.phoneQR.layer.cornerRadius = theme::kRadiusCard;
    [self.phoneQR.widthAnchor constraintEqualToConstant:theme::kPhoneQR + 24].active = YES;
    [self.phoneQR.heightAnchor constraintEqualToConstant:theme::kPhoneQR + 24].active = YES;
    self.phoneQR.hidden = YES;
    self.phoneExpiry = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    self.phoneButtons = Row(@[]);
    self.phoneButtons.spacing = theme::kButtonGap;
    NSStackView* stack = [NSStackView stackViewWithViews:@[ eyebrow, heading, stateRow, self.phoneLine, self.phoneQR, self.phoneExpiry, self.phoneButtons ]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 18;
    stack.edgeInsets = NSEdgeInsetsMake(36, 36, 36, 36);
    [stack.widthAnchor constraintEqualToConstant:theme::kPhoneWidth].active = YES;
    stack.wantsLayer = YES;
    stack.layer.backgroundColor = theme::panel(0.97).CGColor;
    stack.layer.cornerRadius = theme::kRadiusPanelLarge;
    stack.layer.borderColor = theme::hairline().CGColor;
    stack.layer.borderWidth = 1;
    stack.layer.shadowColor = theme::shadow().CGColor;
    stack.layer.shadowOpacity = float(theme::kShadowOpacityHigh);
    stack.layer.shadowRadius = 40;
    stack.layer.shadowOffset = CGSizeMake(0, -16);
    self.phonePanel = [self cornerWithContent:stack];
}
- (void)showPhone:(BOOL)thenWindow {
    if (!self.phonePanel) return;
    self.phoneThenWindow = thenWindow;
    [self hideStrip];
    self.phoneSignature = nil;
    [self renderPhone];
    [self layoutPanels];
    self.phonePanel.ignoresMouseEvents = NO;
    [self.phonePanel show:YES];
    [self setCursorVisible:YES];
}
- (void)hidePhone {
    if (!self.phonePanel.shown) return;
    self.phonePanel.ignoresMouseEvents = YES;
    [self.phonePanel show:NO];
    self.pairingText = nil; // the code goes with the panel
    self.phoneQR.image = nil;
}
- (void)phoneToWindow {
    [self hidePhone];
    [self showStrip];
}
- (void)renderPhone {
    const madoverse::ModeMachine m = [self machine];
    madoverse::PhoneWords w = madoverse::phoneWords(m);
    // The switch to the stereo mode did not happen: the Window's words, not a wait without end.
    NSDictionary* experience = Dict(self.status[@"experience"]);
    if (![Str(experience[@"eye_source"]) isEqualToString:@"phone"] && !Bool(experience[@"switching"]) && Str(experience[@"last_error"]).length) {
        w.state = "切り替えられませんでした";
        w.line = Utf8(Str(experience[@"last_error"]));
        w.offerPairing = false;
    }
    const NSTimeInterval left = self.pairingUntil - NSDate.timeIntervalSinceReferenceDate;
    if (self.pairingText.length && left <= 0) self.pairingText = nil; // expired
    if (w.ready) self.pairingText = nil;                             // connected: the code is not needed
    NSDictionary* device = Dict(Dict(Dict(self.status[@"experience"])[@"phone"])[@"device"]);
    NSString* signature = [NSString stringWithFormat:@"%@|%@|%d|%d|%@", NS(w.state), NS(w.line), self.pairingText.length > 0, w.ready, Str(device[@"name"])];
    self.phoneExpiry.stringValue = self.pairingText.length ? [NSString stringWithFormat:@"このQRコードは、あと %d:%02d 有効です（1回だけ使えます）", int(left) / 60, int(left) % 60] : @"";
    self.phoneExpiry.hidden = !self.pairingText.length;
    if ([signature isEqualToString:self.phoneSignature ?: @""]) return;
    self.phoneSignature = signature;
    self.phoneState.stringValue = w.ready && device ? [NSString stringWithFormat:@"%@ · %@", NS(w.state), Str(device[@"name"])] : NS(w.state);
    self.phoneDot.layer.backgroundColor = (w.ready ? theme::accent() : m.phoneKnown && !m.phoneConfigured ? theme::problemDot() : theme::dotOff()).CGColor;
    self.phoneLine.stringValue = NS(w.line);
    self.phoneQR.hidden = !self.pairingText.length;
    self.phoneQR.image = self.pairingText.length ? QRImage(self.pairingText, theme::kPhoneQR) : nil; // expired or used: gone
    ClearStack(self.phoneButtons);
    __weak MVAppUI* weakSelf = self;
    if (w.offerPairing && !self.pairingText.length)
        [self.phoneButtons addArrangedSubview:Pill(m.phoneDevices ? @"別のスマートフォンをつなぐ" : @"ペアリングを始める", MVPillPrimary, ^{
                               [weakSelf startPairing];
                           })];
    [self.phoneButtons addArrangedSubview:Pill(self.phoneThenWindow ? (w.ready ? @"窓へ" : @"あとで · 窓へ") : @"閉じる", w.ready ? MVPillPrimary : MVPillOutline, ^{
                           if (weakSelf.phoneThenWindow) [weakSelf phoneToWindow];
                           else [weakSelf hidePhone];
                       })];
    [self layoutPanels];
    // Connected after the start: on to the window by itself in a moment.
    if (w.ready && self.phoneThenWindow && !self.phoneClosing) {
        self.phoneClosing = YES;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(1.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            weakSelf.phoneClosing = NO;
            if (weakSelf.phonePanel.shown && madoverse::phoneWords([weakSelf machine]).ready) [weakSelf phoneToWindow];
        });
    }
}
- (void)startPairing {
    __weak MVAppUI* weakSelf = self;
    [self.api post:@"/api/v1/phone/pairing"
              body:@{}
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  MVAppUI* s = weakSelf;
                  if (status != 200) {
                      [s notice:[@"ペアリングを始められませんでした：" stringByAppendingString:Failure(status, json)]];
                      return;
                  }
                  s.pairingText = Str(Dict(json)[@"qr_text"]);
                  s.pairingUntil = NSDate.timeIntervalSinceReferenceDate + std::max(0.0, Num(Dict(json)[@"expires_in_s"], 300));
                  s.phoneSignature = nil;
                  if (!s.phonePanel.shown) [s showPhone:NO];
                  [s renderPhone];
              }];
}

#pragma mark the mode's controls with the strip (ModeShell.dc.html)

// The mode button: the modes to switch to at once (one that cannot be chosen with its reason), and
// the mode screen.
- (void)modeMenu:(id)sender {
    NSMenu* menu = [[NSMenu alloc] initWithTitle:@"モード"];
    menu.autoenablesItems = NO;
    const BOOL switching = Bool(Dict(self.status[@"experience"])[@"switching"]);
    const auto rows = madoverse::modeRows([self modeInfos], [self machine]);
    for (const auto& r : rows) {
        NSMutableAttributedString* title = [[NSMutableAttributedString alloc]
            initWithString:[NSString stringWithFormat:@"%@  ", NS(r.number)]
                attributes:@{NSFontAttributeName : theme::mono(theme::kLabelSize), NSForegroundColorAttributeName : theme::accent()}];
        [title appendAttributedString:[[NSAttributedString alloc] initWithString:NS(r.title) attributes:@{NSFontAttributeName : theme::body(theme::kMenuTextSize, 500)}]];
        [title appendAttributedString:[[NSAttributedString alloc]
                                          initWithString:[@"  " stringByAppendingString:NS(r.titleEn)]
                                              attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:theme::kLabelSize weight:NSFontWeightMedium],
                                                           NSForegroundColorAttributeName : theme::textMuted()}]];
        NSMenuItem* item = [menu addItemWithTitle:NS(r.title) action:@selector(chooseMode:) keyEquivalent:@""];
        item.attributedTitle = title;
        item.target = self;
        item.representedObject = NS(r.id);
        item.state = r.current ? NSControlStateValueOn : NSControlStateValueOff;
        item.enabled = r.ready && !switching;
        if (!r.ready) {
            item.toolTip = NS(r.reason);
            [menu addItemWithTitle:[@"　" stringByAppendingString:NS(r.reason)] action:nil keyEquivalent:@""].enabled = NO;
        }
    }
    if (rows.empty()) [menu addItemWithTitle:@"（まだ読み込んでいません）" action:nil keyEquivalent:@""].enabled = NO;
    [menu addItem:NSMenuItem.separatorItem];
    NSMenuItem* screen = [menu addItemWithTitle:@"すべてのモードを見る →" action:@selector(openModes:) keyEquivalent:@""];
    screen.target = self;
    NSView* view = [sender isKindOfClass:NSView.class] ? sender : nil;
    // Below the button, whichever way its coordinates run.
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, view.isFlipped ? NSHeight(view.bounds) + 6 : -6) inView:view];
}
- (void)chooseMode:(NSMenuItem*)item {
    NSString* modeId = Str(item.representedObject);
    if (Bool(Dict([self modeDict:modeId])[@"current"])) return;
    NSString* eye = [self eyeOfMode:modeId];
    __weak MVAppUI* weakSelf = self;
    [self.api post:@"/api/v1/experience"
              body:@{@"mode" : modeId}
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  MVAppUI* s = weakSelf;
                  if (status == 200 || status == 202) {
                      [s notice:[NSString stringWithFormat:@"「%@」に切り替えます", [s titleOfMode:modeId]]];
                      if ([eye isEqualToString:@"phone"]) [s showPhone:YES]; // the phone: its connection first
                  } else {
                      NSString* reason = Str(Dict(json)[@"reason"]);
                      [s notice:reason.length ? reason : [@"切り替えられませんでした：" stringByAppendingString:Failure(status, json)]];
                  }
                  [s refreshStatus];
              }];
}
- (NSDictionary*)modeDict:(NSString*)modeId {
    for (id raw in Arr(Dict(self.status[@"experience"])[@"modes"]))
        if ([Str(Dict(raw)[@"id"]) isEqualToString:modeId]) return Dict(raw);
    return nil;
}
- (void)openModes:(id)sender {
    (void)sender;
    self.modesFromHome = NO;
    self.modeChosen = nil;
    [self showModes];
}

// The mode's settings panel on the right: from the small table per mode (madoverse::modeSettings),
// with general parts (toggle, range, action); each change goes to the Window's own API.
- (void)buildSettings {
    NSStackView* rows = nil;
    NSScrollView* scroll = ScrollingStack(&rows);
    rows.edgeInsets = NSEdgeInsetsZero;
    rows.spacing = 6;
    self.settingsRows = rows;
    NSTextField* title = ThemeLabel(theme::body(18, 700), theme::ink());
    title.stringValue = @"モードの設定";
    self.settingsTitle = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    NSStackView* names = [NSStackView stackViewWithViews:@[ title, self.settingsTitle ]];
    names.orientation = NSUserInterfaceLayoutOrientationVertical;
    names.alignment = NSLayoutAttributeLeading;
    names.spacing = 2;
    [names setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    MVRoundButton* close = RoundButton(@"xmark", 13, @"閉じる", self, @selector(toggleSettings:));
    close.fill = theme::hover();
    NSStackView* head = Row(@[ names, close ]);
    NSStackView* stack = [NSStackView stackViewWithViews:@[ head, scroll ]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 6;
    stack.edgeInsets = NSEdgeInsetsMake(18, 18, 18, 18);
    [head.widthAnchor constraintEqualToConstant:theme::kSettingsWidth - 36].active = YES;
    [scroll.widthAnchor constraintEqualToConstant:theme::kSettingsWidth - 36].active = YES;
    self.settingsHeight = [scroll.heightAnchor constraintEqualToConstant:theme::kSettingsHeight];
    self.settingsHeight.active = YES;
    stack.wantsLayer = YES;
    stack.layer.backgroundColor = theme::panel(0.97).CGColor;
    stack.layer.cornerRadius = theme::kRadiusPanel + 2;
    stack.layer.shadowColor = theme::shadow().CGColor;
    stack.layer.shadowOpacity = float(theme::kShadowOpacity);
    stack.layer.shadowRadius = 30;
    stack.layer.shadowOffset = CGSizeMake(0, -12);
    self.settingsPanel = [self cornerWithContent:stack];
}
- (void)toggleSettings:(id)sender {
    (void)sender;
    const BOOL show = !self.settingsPanel.shown;
    if (show) {
        self.settingsSignature = nil;
        [self renderSettings];
        [self layoutPanels];
    }
    self.settingsPanel.ignoresMouseEvents = !show;
    [self.settingsPanel show:show];
}
// The value of a setting now, from the status.
- (double)settingValue:(NSString*)key {
    NSDictionary* s = self.status;
    if ([key isEqualToString:@"tracking"]) return Bool(Dict(s[@"tracking"])[@"enabled"]);
    if ([key isEqualToString:@"motion_gain"]) return Num(Arr(Dict(s[@"viewpoint"])[@"gain"]).firstObject, 1);
    if ([key isEqualToString:@"glass_drops"]) return Bool(Dict(s[@"glass_drops_setting"])[@"enabled"]);
    if ([key isEqualToString:@"rain"]) return std::round(Num(Dict(s[@"glass_drops_setting"])[@"scale"], 1) * 100);
    return 0;
}
- (void)renderSettings {
    if (!self.settingsPanel) return;
    NSDictionary* experience = Dict(self.status[@"experience"]);
    NSString* mode = Str(experience[@"mode"]);
    const BOOL drops = Dict(self.status[@"glass_drops"]) != nil;
    const BOOL game = Dict(experience[@"game"])[@"figures"] != nil;
    auto table = madoverse::modeSettings(Utf8(mode), drops, game);
    NSMutableString* signature = [NSMutableString stringWithFormat:@"%@|%d%d", mode, drops, game];
    for (const auto& st : table) [signature appendFormat:@"|%s=%g", st.key.c_str(), [self settingValue:NS(st.key)]];
    if ([signature isEqualToString:self.settingsSignature ?: @""]) return;
    if (NSEvent.pressedMouseButtons) return; // not under a slider being dragged
    self.settingsSignature = signature;
    self.settingsTitle.stringValue = [NSString stringWithFormat:@"%@ · %@", Str(experience[@"title"]), Str([self modeDict:mode][@"title_en"])];
    ClearStack(self.settingsRows);
    const CGFloat width = theme::kSettingsWidth - 36;
    __weak MVAppUI* weakSelf = self;
    for (const auto& st : table) {
        NSString* key = NS(st.key);
        NSTextField* label = ThemeLabel(theme::body(theme::kMenuTextSize), theme::ink());
        label.stringValue = NS(st.label);
        [label setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSView* row = nil;
        if (st.kind == madoverse::SettingKind::toggle) {
            MVSwitch* toggle = Switch([self settingValue:key] != 0, NS(st.label), ^(BOOL on) {
                [weakSelf applySetting:key value:@(on)];
            });
            NSStackView* line = Row(@[ label, toggle ]);
            [line.heightAnchor constraintGreaterThanOrEqualToConstant:theme::kElementRowHeight].active = YES;
            row = line;
        } else if (st.kind == madoverse::SettingKind::range) {
            const double lo = st.min, step = st.step;
            const double hi = [key isEqualToString:@"rain"] ? Num(Dict(self.status[@"glass_drops_setting"])[@"max_scale"], st.max / 100) * 100 : st.max;
            NSString* unit = NS(st.unit);
            const double now = [self settingValue:key];
            NSTextField* shown = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
            shown.stringValue = [NSString stringWithFormat:step >= 1 ? @"%.0f%@" : @"%.2f%@", now, unit];
            NSSlider* slider = [NSSlider sliderWithValue:now minValue:lo maxValue:hi target:nil action:nil];
            slider.continuous = NO;
            slider.controlSize = NSControlSizeSmall;
            slider.trackFillColor = theme::accent();
            Relabel(slider, NS(st.label));
            __weak NSSlider* weakSlider = slider;
            OnAction(slider, ^{
                double v = weakSlider.doubleValue;
                if (step > 0) v = lo + std::round((v - lo) / step) * step;
                shown.stringValue = [NSString stringWithFormat:step >= 1 ? @"%.0f%@" : @"%.2f%@", v, unit];
                [weakSelf applySetting:key value:@(v)];
            });
            NSStackView* top = Row(@[ label, shown ]);
            NSStackView* col = [NSStackView stackViewWithViews:@[ top, slider ]];
            col.orientation = NSUserInterfaceLayoutOrientationVertical;
            col.alignment = NSLayoutAttributeLeading;
            col.spacing = 6;
            col.edgeInsets = NSEdgeInsetsMake(8, 0, 8, 0);
            [top.widthAnchor constraintEqualToConstant:width].active = YES;
            [slider.widthAnchor constraintEqualToConstant:width].active = YES;
            row = col;
        } else if (st.kind == madoverse::SettingKind::action) {
            MVPillButton* act = Pill(NS(st.label), MVPillOutline, ^{
                [weakSelf applySetting:key value:@YES];
            });
            NSStackView* line = Row(@[ act ]);
            line.edgeInsets = NSEdgeInsetsMake(6, 0, 6, 0);
            row = line;
        }
        if (!row) continue;
        [self.settingsRows addArrangedSubview:row];
        [row.widthAnchor constraintEqualToConstant:width].active = YES;
    }
    if (table.empty()) [self.settingsRows addArrangedSubview:Wrapping(@"このモードで変えられる設定はありません。", width)];
    // As tall as the rows, up to the most (then it scrolls).
    [self.settingsRows layoutSubtreeIfNeeded];
    self.settingsHeight.constant = std::min(theme::kSettingsHeight, std::ceil(self.settingsRows.fittingSize.height));
}
// A change to the Window's own API (the same as the menus'); the status then shows it.
- (void)applySetting:(NSString*)key value:(id)value {
    self.lastActivity = NSDate.timeIntervalSinceReferenceDate;
    if ([key isEqualToString:@"tracking"]) [self post:@"/api/v1/tracking" body:@{@"enabled" : value}];
    else if ([key isEqualToString:@"motion_gain"]) [self post:@"/api/v1/viewpoint" body:@{@"gain" : @[ value, value, value ]}];
    else if ([key isEqualToString:@"glass_drops"]) [self post:@"/api/v1/glass-drops" body:@{@"enabled" : value}];
    else if ([key isEqualToString:@"rain"]) [self post:@"/api/v1/glass-drops" body:@{@"scale" : @([value doubleValue] / 100)}];
    else if ([key isEqualToString:@"game_reset"]) {
        __weak MVAppUI* weakSelf = self;
        [self.api post:@"/api/v1/experience/game"
                  body:@{@"action" : @"reset"}
                  done:^(NSInteger status, id json, NSData* data) {
                      (void)data;
                      [weakSelf notice:status < 300 ? @"ゲームを最初からにしました" : [@"やり直せませんでした：" stringByAppendingString:Failure(status, json)]];
                      [weakSelf refreshStatus];
                  }];
    } else if ([key isEqualToString:@"phone_pairing"]) {
        if (self.settingsPanel.shown) [self toggleSettings:nil];
        [self showPhone:NO];
        [self startPairing];
    }
    self.settingsSignature = nil;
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
        [self stepHomeBackdrop:amount];
        [self renderHome];
    }
}
// Home's ground moves with the real eye while the face is followed, else by a slow sway of its own
// (Home.dc.html, D4), and keeps still with reduced motion. The Window's eye is never touched.
- (void)stepHomeBackdrop:(double)aberration {
    if (self.reduceMotion) {
        [self.homeBackdrop holdStill];
        return;
    }
    self.homeSwayT += theme::kAberrationStepS;
    double tx = 0, ty = 0;
    const BOOL following = Bool(Dict(self.status[@"tracking"])[@"enabled"]) && [Str(Dict(self.status[@"eye"])[@"state"]) isEqualToString:@"tracking"];
    NSArray* eye = Arr(Dict(self.status[@"eye"])[@"render_eye_world_m"]);
    if (following && eye.count == 3) { // the design's readout: x 120 mm and y 80 mm to the edge
        tx = std::max(-1.5, std::min(1.5, 1000 * Num(eye[0], 0) / 120));
        ty = std::max(-1.5, std::min(1.5, -1000 * Num(eye[1], 0) / 80));
    } else {
        const double t = self.homeSwayT;
        tx = 0.55 * (0.32 * std::sin(t * 0.63) + 0.18 * std::sin(t * 1.71 + 1.3) + 0.07 * std::sin(t * 4.1 + 0.4));
        ty = 0.55 * (0.22 * std::sin(t * 0.47 + 2.0) + 0.12 * std::sin(t * 1.33 + 0.7) + 0.05 * std::sin(t * 3.3));
    }
    [self.homeBackdrop stepTowardX:tx y:ty aberration:std::max(1.2, aberration * 1.4)];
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
    // The mode's settings on the right below the corner; the phone's card at the middle; the mode screen whole.
    if (self.settingsPanel) {
        const NSSize se = Fit(self.settingsPanel);
        Place(self.settingsPanel, NSMakeRect(NSMaxX(f) - theme::kSettingsRight - se.width - r, NSMaxY(f) - theme::kSettingsTop - se.height - r, se.width + 2 * r,
                                             se.height + 2 * r));
    }
    if (self.phonePanel) {
        const NSSize ph = Fit(self.phonePanel);
        Place(self.phonePanel, NSMakeRect(NSMidX(f) - ph.width / 2 - r, NSMidY(f) - ph.height / 2 - r, ph.width + 2 * r, ph.height + 2 * r));
    }
    if (self.modesPanel && !NSEqualRects(self.modesPanel.frame, f)) [self.modesPanel setFrame:f display:NO];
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
    [modes addItem:NSMenuItem.separatorItem];
    [self add:modes title:@"すべてのモードを見る…" action:@selector(openModes:) key:nil];
    modeItem.submenu = modes;
    return modeItem;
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
    for (NSWindow* panel in @[
             self.strip, self.topLeft, self.topRight, self.bottomLeft, self.bottomRight, self.alignPanel, self.noticePanel, self.homePanel, self.modesPanel,
             self.settingsPanel, self.phonePanel
         ])
        panel.level = level;
}

@end
