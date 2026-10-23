// The depth library (docs/madoverse/ui-design-brief.md 4.7, design/LibraryDepth.dc.html), the library
// window's second view, compiled with ARC. The scenes float as white-edged prints at depths taken
// from their ids (app_strip.hpp depthPlace: the same place however the library is ordered); farther
// ones are smaller, fainter and blurred. Drag to move, scroll or pinch to come nearer, −/+/% below;
// a print chosen comes forward and to the middle, and the window's own panel shows it. Filtered out:
// sunk to the back. Behind them, contour lines and a blurred blue light.
//
// The prints move with the real eye (the Window's /api/v1/status, read at 10 Hz, eased by 0.08); only
// with tracking off or no face, a slow sway of their own (D4, the default); with reduced motion,
// neither, and no fringes. This is not the window: the Window's eye is never touched.
#import "madoverse/app_ui_shared_macos.h"

#import <CoreImage/CoreImage.h>
#import <CoreText/CoreText.h>
#import <QuartzCore/QuartzCore.h>

// a ?: b, the usual Objective-C fallback.
#pragma clang diagnostic ignored "-Wgnu-conditional-omitted-operand"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>

#include "madoverse/app_strip.hpp"

namespace {

constexpr CGFloat kCardWidth = 280, kCardEdge = 8, kCardImage = 170, kCardText = 40, kCardRadius = 4;
constexpr CGFloat kCardHeight = kCardEdge + kCardImage + kCardText;

// The contour lines (the design's ringPath): around six centres, wobbled rings, every fourth in blue.
CGPathRef Contours(bool accentRings) {
    CGMutablePathRef p = CGPathCreateMutable();
    const double centres[6][5] = {{-760, -320, 10, 48, 0.3}, {520, -460, 8, 54, 1.7}, {180, 360, 11, 46, 2.6},
                                  {-480, 460, 7, 52, 4.1},   {1000, 260, 9, 50, 5.2}, {-1180, 180, 6, 56, 3.3}};
    for (const auto& c : centres)
        for (int k = 1; k <= int(c[2]); ++k) {
            if ((k % 4 == 0) != accentRings) continue;
            const double r = c[3] * k, ph = c[4];
            for (int j = 0; j < 44; ++j) {
                const double a = j / 44.0 * 2 * M_PI;
                const double rr = r * (1 + 0.16 * std::sin(3 * a + ph + k * 0.15) + 0.09 * std::sin(5 * a - ph * 1.3 + k * 0.1) + 0.05 * std::sin(2 * a + ph * 2));
                const CGFloat x = CGFloat(c[0] + rr * std::cos(a) * 1.3), y = CGFloat(c[1] + rr * std::sin(a));
                if (j == 0) CGPathMoveToPoint(p, nullptr, x, y);
                else CGPathAddLineToPoint(p, nullptr, x, y);
            }
            CGPathCloseSubpath(p);
        }
    return p;
}

CATextLayer* Text(NSAttributedString* s) {
    CATextLayer* t = [CATextLayer layer];
    t.string = s;
    t.truncationMode = kCATruncationEnd;
    t.contentsScale = 2;
    t.actions = @{@"contents" : NSNull.null, @"bounds" : NSNull.null, @"position" : NSNull.null};
    return t;
}
NSAttributedString* Words(NSString* s, NSFont* font, NSColor* colour) {
    return [[NSAttributedString alloc] initWithString:s ?: @""
                                           attributes:@{NSFontAttributeName : font, (__bridge NSString*)kCTForegroundColorAttributeName : (__bridge id)colour.CGColor}];
}

} // namespace

// One print: a holder (moved, scaled, faded, blurred) with the two fringes and the white card.
@interface MVDepthCard : NSObject
@property(nonatomic, copy) NSString* key;
@property(nonatomic, strong) CALayer* holder;
@property(nonatomic, strong) CALayer* red;
@property(nonatomic, strong) CALayer* blue;
@property(nonatomic, strong) CALayer* image;
@property(nonatomic, strong) CATextLayer* title;
@property(nonatomic, strong) CATextLayer* line;
@property(nonatomic, strong) CALayer* chip;
@property(nonatomic) madoverse::DepthCard place;
@property(nonatomic) BOOL inFilter;
@property(nonatomic) double blurShown;
@end
@implementation MVDepthCard
@end

// The canvas: a layer-hosting view (its layers are ours; the controls are its siblings).
@interface MVDepthCanvas : NSView
@property(nonatomic, weak) MVDepthLibraryView* owner;
@end

@interface MVDepthLibraryView ()
@property(nonatomic, strong) MVDepthCanvas* canvas;
@property(nonatomic, strong) CALayer* glow;
@property(nonatomic, strong) CAShapeLayer* rings;
@property(nonatomic, strong) CAShapeLayer* accentRings;
@property(nonatomic, strong) NSMutableDictionary<NSString*, MVDepthCard*>* cards;
@property(nonatomic, strong) NSTextField* zoomLabel;
@property(nonatomic, strong) NSTimer* timer;
@property(nonatomic) madoverse::DepthView view;   // drawn now
@property(nonatomic) madoverse::DepthView target; // eased towards
@property(nonatomic) double t, burst, fringe;
@property(nonatomic) unsigned steps;
@property(nonatomic) BOOL following;
@property(nonatomic) BOOL moved;
@property(nonatomic, copy) NSString* hover;
@property(nonatomic, copy) NSString* chosenKey;
@property(nonatomic, copy) NSString* stacking; // the prints' order last drawn, back to front
- (void)pressAt:(NSPoint)p;
- (void)hoverAt:(NSPoint)p;
- (void)dragBy:(NSSize)d;
- (void)zoomBy:(double)factor;
@end

@implementation MVDepthCanvas {
    NSTrackingArea* _area;
}
- (BOOL)isFlipped {
    return YES;
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_area) [self removeTrackingArea:_area];
    _area = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                         options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
                                           owner:self
                                        userInfo:nil];
    [self addTrackingArea:_area];
}
- (void)mouseDown:(NSEvent*)event {
    (void)event;
    self.owner.moved = NO;
    [NSCursor.closedHandCursor push];
}
- (void)mouseDragged:(NSEvent*)event {
    if (std::abs(event.deltaX) + std::abs(event.deltaY) > 1) self.owner.moved = YES;
    [self.owner dragBy:NSMakeSize(event.deltaX, event.deltaY)];
}
- (void)mouseUp:(NSEvent*)event {
    [NSCursor pop];
    if (!self.owner.moved) [self.owner pressAt:[self convertPoint:event.locationInWindow fromView:nil]];
}
- (void)mouseMoved:(NSEvent*)event {
    [self.owner hoverAt:[self convertPoint:event.locationInWindow fromView:nil]];
}
- (void)mouseExited:(NSEvent*)event {
    (void)event;
    self.owner.hover = nil;
}
- (void)scrollWheel:(NSEvent*)event {
    const double k = event.hasPreciseScrollingDeltas ? 0.0015 : 0.05;
    [self.owner zoomBy:std::exp(event.scrollingDeltaY * k)];
}
- (void)magnifyWithEvent:(NSEvent*)event {
    [self.owner zoomBy:1 + event.magnification];
}
- (void)resetCursorRects {
    [self addCursorRect:self.bounds cursor:NSCursor.openHandCursor];
}
@end

@implementation MVDepthLibraryView

- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _cards = [NSMutableDictionary dictionary];
        _view.zoom = _target.zoom = 1;
        self.wantsLayer = YES;
        self.layer.cornerRadius = theme::kRadiusPanel;
        self.layer.masksToBounds = YES;
        _canvas = [[MVDepthCanvas alloc] initWithFrame:frame];
        _canvas.owner = self;
        CALayer* root = [CALayer layer];
        root.backgroundColor = theme::rgb(0xE7EBF4).CGColor;
        root.geometryFlipped = YES; // y down, as the design measures
        _canvas.layer = root;       // layer-hosting
        _canvas.wantsLayer = YES;
        _canvas.layerUsesCoreImageFilters = YES; // the blur of the far prints
        CAGradientLayer* glow = [CAGradientLayer layer];
        glow.type = kCAGradientLayerRadial;
        glow.colors = @[ (id)theme::accent(0.16).CGColor, (id)theme::accent(0).CGColor ];
        glow.startPoint = CGPointMake(0.5, 0.5);
        glow.endPoint = CGPointMake(1, 1);
        glow.bounds = CGRectMake(0, 0, 900, 700);
        glow.actions = @{@"position" : NSNull.null};
        _glow = glow;
        [root addSublayer:glow];
        for (int accent = 0; accent < 2; ++accent) {
            CAShapeLayer* s = [CAShapeLayer layer];
            CGPathRef path = Contours(accent == 1);
            s.path = path;
            CGPathRelease(path);
            s.fillColor = nil;
            s.strokeColor = (accent ? theme::rgb(0xB9C1EC) : NSColor.whiteColor).CGColor;
            s.lineWidth = accent ? 1.1 : 1.3;
            s.lineJoin = kCALineJoinRound;
            s.actions = @{@"position" : NSNull.null};
            [root addSublayer:s];
            if (accent) _accentRings = s;
            else _rings = s;
        }
        _canvas.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:_canvas];
        // Below: how to move, and −, the zoom (to 100 %), +.
        NSTextField* hint = ThemeLabel(theme::mono(theme::kLabelSize), theme::rgb(0x4A5070));
        hint.stringValue = @"ドラッグで移動 · スクロールで拡大縮小";
        __weak MVDepthLibraryView* weakSelf = self;
        MVPillButton* minus = Pill(@"−", MVPillOutline, ^{
            [weakSelf zoomBy:1 / 1.2];
        });
        self.zoomLabel = ThemeLabel(theme::mono(theme::kLabelSize), theme::ink());
        self.zoomLabel.alignment = NSTextAlignmentCenter;
        [self.zoomLabel.widthAnchor constraintEqualToConstant:44].active = YES;
        MVPillButton* reset = Pill(@"％", MVPillOutline, ^{
            [weakSelf resetView];
        });
        Relabel(reset, @"元に戻す");
        MVPillButton* plus = Pill(@"＋", MVPillOutline, ^{
            [weakSelf zoomBy:1.2];
        });
        NSStackView* zoom = Row(@[ minus, self.zoomLabel, plus, reset ]);
        zoom.spacing = 6;
        for (NSView* v in @[ hint, zoom ]) {
            v.translatesAutoresizingMaskIntoConstraints = NO;
            [self addSubview:v];
        }
        [NSLayoutConstraint activateConstraints:@[
            [_canvas.leadingAnchor constraintEqualToAnchor:self.leadingAnchor], [_canvas.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
            [_canvas.topAnchor constraintEqualToAnchor:self.topAnchor], [_canvas.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
            [hint.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:18], [hint.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-16],
            [zoom.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-14], [zoom.centerYAnchor constraintEqualToAnchor:hint.centerYAnchor],
        ]];
    }
    return self;
}

// The scenes as prints: key, title, line ("#01 · 写真"), image, active, in the filter (see the header).
- (void)setPrints:(NSArray<NSDictionary*>*)prints chosen:(NSString*)chosen {
    NSMutableSet* keep = [NSMutableSet set];
    for (NSDictionary* p in prints) {
        NSString* key = Str(p[@"key"]);
        [keep addObject:key];
        MVDepthCard* c = self.cards[key];
        if (!c) {
            c = [self makeCard:key];
            c.place = madoverse::depthPlace(Utf8(Str(p[@"pack_id"])), Bool(p[@"new"]));
            self.cards[key] = c;
            [self.canvas.layer addSublayer:c.holder];
        }
        c.inFilter = Bool(p[@"in_filter"]);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        c.image.contents = LayerImage([p[@"image"] isKindOfClass:NSImage.class] ? p[@"image"] : SceneImage(nil, NSMakeSize(264, 170), 0));
        c.title.string = Words(Str(p[@"title"]), theme::body(13, 500), theme::ink());
        c.line.string = Words(Str(p[@"line"]), theme::mono(theme::kLabelSize), theme::rgb(0x5A5F78));
        c.chip.hidden = !Bool(p[@"active"]);
        c.holder.name = Str(p[@"title"]);
        [CATransaction commit];
    }
    for (NSString* key in self.cards.allKeys)
        if (![keep containsObject:key]) {
            [self.cards[key].holder removeFromSuperlayer];
            [self.cards removeObjectForKey:key];
        }
    if (![chosen ?: @"" isEqualToString:self.chosenKey ?: @""]) [self choose:chosen];
    [self layoutPrints];
}
// The design spreads the prints over a board about 1300 x 760 pt; a smaller canvas draws them closer
// together (the prints keep their size).
- (double)spread {
    const CGRect b = self.canvas.layer.bounds;
    return std::clamp(std::min(b.size.width / 1300, b.size.height / 760) * 1.4, 0.35, 1.0);
}
- (madoverse::DepthCard)fitted:(madoverse::DepthCard)c {
    const double f = [self spread];
    c.x *= f;
    c.y *= f;
    return c;
}

- (MVDepthCard*)makeCard:(NSString*)key {
    MVDepthCard* c = [[MVDepthCard alloc] init];
    c.key = key;
    c.blurShown = -1;
    NSDictionary* still = @{@"position" : NSNull.null, @"bounds" : NSNull.null, @"transform" : NSNull.null, @"contents" : NSNull.null,
                            @"hidden" : NSNull.null, @"zPosition" : NSNull.null};
    c.holder = [CALayer layer];
    c.holder.bounds = CGRectMake(0, 0, kCardWidth, kCardHeight);
    c.holder.actions = @{@"position" : NSNull.null, @"transform" : NSNull.null, @"zPosition" : NSNull.null, @"filters" : NSNull.null,
                         @"opacity" : [CABasicAnimation animationWithKeyPath:@"opacity"]};
    for (int side = 0; side < 2; ++side) { // the fringes behind the print
        CALayer* f = [CALayer layer];
        f.bounds = c.holder.bounds;
        f.anchorPoint = CGPointZero;
        f.cornerRadius = kCardRadius;
        f.backgroundColor = (side ? theme::rgb(0xFF2D6F, 0.5) : theme::rgb(0x00B4FF, 0.5)).CGColor;
        f.actions = still;
        [c.holder addSublayer:f];
        if (side) c.red = f;
        else c.blue = f;
    }
    CALayer* body = [CALayer layer];
    body.frame = c.holder.bounds;
    body.backgroundColor = NSColor.whiteColor.CGColor;
    body.cornerRadius = kCardRadius;
    body.shadowColor = theme::shadow().CGColor;
    body.shadowOpacity = float(theme::kShadowOpacity);
    body.shadowRadius = 14;
    body.shadowOffset = CGSizeMake(0, 8);
    body.actions = still;
    [c.holder addSublayer:body];
    c.image = [CALayer layer];
    c.image.frame = CGRectMake(kCardEdge, kCardEdge, kCardWidth - 2 * kCardEdge, kCardImage);
    c.image.contentsGravity = kCAGravityResizeAspectFill;
    c.image.masksToBounds = YES;
    c.image.backgroundColor = theme::paperBlue().CGColor;
    c.image.actions = still;
    [body addSublayer:c.image];
    c.title = Text(nil);
    c.title.frame = CGRectMake(kCardEdge + 2, kCardEdge + kCardImage + 12, 150, 18);
    [body addSublayer:c.title];
    c.line = Text(nil);
    c.line.alignmentMode = kCAAlignmentRight;
    c.line.frame = CGRectMake(kCardWidth - kCardEdge - 2 - 104, kCardEdge + kCardImage + 13, 104, 16);
    [body addSublayer:c.line];
    // 表示中 on the picture.
    c.chip = [CALayer layer];
    c.chip.frame = CGRectMake(kCardEdge + 8, kCardEdge + 8, 64, 22);
    c.chip.backgroundColor = NSColor.whiteColor.CGColor;
    c.chip.cornerRadius = 11;
    c.chip.actions = still;
    CALayer* dot = [CALayer layer];
    dot.frame = CGRectMake(8, 8, 6, 6);
    dot.cornerRadius = 3;
    dot.backgroundColor = theme::accent().CGColor;
    [c.chip addSublayer:dot];
    CATextLayer* words = Text(Words(@"表示中", theme::mono(theme::kLabelSize), theme::ink()));
    words.frame = CGRectMake(20, 4, 44, 16);
    [c.chip addSublayer:words];
    [body addSublayer:c.chip];
    return c;
}

- (void)layoutPrints {
    const CGRect b = self.canvas.layer.bounds;
    const CGPoint mid = CGPointMake(CGRectGetMidX(b), CGRectGetMidY(b));
    const madoverse::DepthView v = self.view;
    const BOOL calm = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    self.glow.position = CGPointMake(mid.x + 30 - v.eyeX * 4, mid.y - 70 - v.eyeY * 2);
    const CGPoint bg = CGPointMake(-v.camX * 0.12 * v.zoom - v.eyeX * 10, -v.camY * 0.12 * v.zoom - v.eyeY * 6);
    self.rings.position = self.accentRings.position = CGPointMake(mid.x + bg.x, mid.y + bg.y);
    for (MVDepthCard* c in self.cards.allValues) {
        const BOOL chosen = [c.key isEqualToString:self.chosenKey ?: @""], hover = [c.key isEqualToString:self.hover ?: @""];
        const madoverse::DepthPose p = madoverse::depthPose([self fitted:c.place], v, c.inFilter, chosen, hover);
        c.holder.position = CGPointMake(mid.x + p.x, mid.y + p.y);
        c.holder.transform = CATransform3DMakeScale(p.scale, p.scale, 1);
        c.holder.zPosition = p.order;
        c.holder.opacity = float(p.opacity);
        // The blur only when it changes (the filter is costly).
        const double blur = calm ? 0 : std::round(p.blur * 2) / 2;
        if (std::abs(blur - c.blurShown) > 0.25) {
            c.blurShown = blur;
            if (blur > 0) {
                CIFilter* f = [CIFilter filterWithName:@"CIGaussianBlur"];
                [f setValue:@(blur) forKey:kCIInputRadiusKey];
                c.holder.filters = @[ f ];
            } else
                c.holder.filters = nil;
        }
        const CGFloat dx = calm ? 0 : CGFloat(self.fringe * p.fringe);
        c.red.position = CGPointMake(dx, 0);
        c.blue.position = CGPointMake(-dx, 0);
        c.red.hidden = c.blue.hidden = dx < 0.3;
    }
    // Back to front in the layer order too (zPosition sorts on screen; the order keeps pictures of
    // the layers, MADOVERSE_UI_SNAPSHOT, right).
    NSArray* sorted = [self.cards.allValues sortedArrayUsingComparator:^NSComparisonResult(MVDepthCard* a, MVDepthCard* b) {
        return a.holder.zPosition < b.holder.zPosition ? NSOrderedAscending : a.holder.zPosition > b.holder.zPosition ? NSOrderedDescending : [a.key compare:b.key];
    }];
    NSString* stacking = [[sorted valueForKey:@"key"] componentsJoinedByString:@"|"];
    if (![stacking isEqualToString:self.stacking ?: @""]) {
        self.stacking = stacking;
        for (MVDepthCard* c in sorted) {
            [c.holder removeFromSuperlayer];
            [self.canvas.layer addSublayer:c.holder];
        }
    }
    [CATransaction commit];
    self.zoomLabel.stringValue = [NSString stringWithFormat:@"%.0f%%", 100 * v.zoom];
}

- (MVDepthCard*)cardAt:(NSPoint)point {
    MVDepthCard* best = nil;
    for (MVDepthCard* c in self.cards.allValues) {
        if (c.holder.opacity < 0.2) continue;
        if (CGRectContainsPoint(c.holder.frame, NSPointToCGPoint(point)) && (!best || c.holder.zPosition > best.holder.zPosition)) best = c;
    }
    return best;
}
- (void)pressAt:(NSPoint)p {
    MVDepthCard* c = [self cardAt:p];
    if (!c) return;
    [self choose:c.key];
    if (self.onPick) self.onPick(c.key);
}
- (void)hoverAt:(NSPoint)p {
    self.hover = [self cardAt:p].key;
}
- (void)dragBy:(NSSize)d {
    madoverse::DepthView t = self.target;
    t.camX -= d.width / std::max(0.1, t.zoom);
    t.camY -= d.height / std::max(0.1, t.zoom);
    self.target = t;
}
- (void)zoomBy:(double)factor {
    madoverse::DepthView t = self.target;
    t.zoom = madoverse::clampDepthZoom(t.zoom * factor);
    self.target = t;
}
- (void)resetView {
    madoverse::DepthView t = self.target;
    t.camX = t.camY = 0;
    t.zoom = 1;
    self.target = t;
}
// Chosen (here or in the grid): it comes forward and to the middle, a little nearer.
- (void)choose:(NSString*)key {
    self.chosenKey = key;
    MVDepthCard* c = key ? self.cards[key] : nil;
    if (!c) return;
    const madoverse::DepthCard place = [self fitted:c.place];
    madoverse::DepthView t = self.target;
    t.camX = place.x;
    t.camY = place.y;
    t.zoom = madoverse::clampDepthZoom(std::max(t.zoom, 1.1));
    self.target = t;
    self.burst = 0.7;
}

- (void)start {
    if (self.timer) return;
    self.timer = [NSTimer timerWithTimeInterval:theme::kAberrationStepS target:self selector:@selector(step) userInfo:nil repeats:YES];
    self.timer.tolerance = theme::kAberrationStepS / 4;
    [NSRunLoop.mainRunLoop addTimer:self.timer forMode:NSRunLoopCommonModes];
}
- (void)stop {
    [self.timer invalidate];
    self.timer = nil;
}

// 30 Hz: the eye (10 Hz from the status), the pan and zoom eased, the fringes, then the prints.
- (void)step {
    if (!self.window.isVisible || self.isHiddenOrHasHiddenAncestor) return;
    self.t += theme::kAberrationStepS;
    if (self.steps++ % 3 == 0 && self.api.ready) {
        __weak MVDepthLibraryView* weakSelf = self;
        [self.api get:@"/api/v1/status"
                 done:^(NSInteger status, id json, NSData* data) {
                     (void)data;
                     MVDepthLibraryView* s = weakSelf;
                     if (status != 200) return;
                     NSDictionary* st = Dict(json);
                     NSArray* eye = Arr(Dict(st[@"eye"])[@"render_eye_world_m"]);
                     s.following = Bool(Dict(st[@"tracking"])[@"enabled"]) && [Str(Dict(st[@"eye"])[@"state"]) isEqualToString:@"tracking"] && eye.count == 3;
                     if (s.following) {
                         madoverse::DepthView t = s.target;
                         t.eyeX = std::clamp(Num(eye[0], 0) / 0.15, -1.0, 1.0); // a 15 cm lean: the full sway
                         t.eyeY = std::clamp(-Num(eye[1], 0) / 0.10, -1.0, 1.0);
                         s.target = t;
                     }
                 }];
    }
    const BOOL calm = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
    madoverse::DepthView t = self.target, v = self.view;
    if (calm) t.eyeX = t.eyeY = 0;
    else if (!self.following) { // D4: a slow sway of its own, only without the real eye
        const double s = self.t;
        t.eyeX = 0.5 * (0.3 * std::sin(s * 0.63) + 0.16 * std::sin(s * 1.71 + 1.3) + 0.06 * std::sin(s * 4.1 + 0.4));
        t.eyeY = 0.5 * (0.2 * std::sin(s * 0.47 + 2.0) + 0.1 * std::sin(s * 1.33 + 0.7) + 0.04 * std::sin(s * 3.3));
    }
    const double ex = v.eyeX, ey = v.eyeY, cx = v.camX, cy = v.camY, z = v.zoom;
    v.eyeX += (t.eyeX - v.eyeX) * theme::kModePreviewEase;
    v.eyeY += (t.eyeY - v.eyeY) * theme::kModePreviewEase;
    v.camX += (t.camX - v.camX) * 0.18;
    v.camY += (t.camY - v.camY) * 0.18;
    v.zoom += (t.zoom - v.zoom) * 0.15;
    self.view = v;
    // The fringes: faster moves, a rare flash (as the logo's, ui-design-brief.md 3.3).
    const double moved = std::abs(v.camX - cx) + std::abs(v.camY - cy) + std::abs(v.zoom - z) * 400;
    const double looked = std::hypot(v.eyeX - ex, v.eyeY - ey);
    self.burst *= 0.88;
    if (double(arc4random_uniform(1u << 24)) / double(1u << 24) < theme::kAberration.burstChance) self.burst = 1;
    self.fringe = calm ? 0 : std::min(12.0, 0.6 + moved * 0.12 + looked * 260 + self.burst * 7);
    [self layoutPrints];
}

@end
