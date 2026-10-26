// The globe (docs/madoverse/ui-design-brief.md 6 C, design/IdeaGlobe.dc.html), the library window's
// third view, and the small globe of the scene panel that sets a place, compiled with ARC. Core
// Graphics draws the earth in the orthographic projection (madoverse/globe.hpp): Natural Earth's
// 1:110m land (third_party/natural-earth/, public domain, committed: nothing is downloaded), the
// graticule and the scenes' places as pins. Drag to turn it; left alone it turns slowly (not with
// reduced motion); a pin or a row chosen turns its place to the front and shows its card.
//
// Places are set by hand (the panel's globe, then 「ここにする」), never read from photos, and kept by
// the Studio in library.json (the controller posts them); this view keeps nothing. A place is personal:
// nothing here logs one.
#import "madoverse/app_ui_shared_macos.h"

#import <QuartzCore/QuartzCore.h>

// a ?: b, the usual Objective-C fallback.
#pragma clang diagnostic ignored "-Wgnu-conditional-omitted-operand"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "madoverse/globe.hpp"

namespace {

constexpr double kStepS = 1.0 / 30;          // the turn's steps while shown
constexpr double kEase = 0.12;                // per step towards where it should face (the design)
constexpr CGFloat kPinHit = 16;               // points around a pin that choose it
constexpr CGFloat kLeftColumn = 290, kCardWidth = 280;

NSColor* Sky() { return theme::rgb(0x0B0E24); }
NSColor* Disc() { return theme::rgb(0x141A52); }
NSColor* Land() { return theme::rgb(0x4650D0, 0.62); }
NSColor* Night() { return theme::rgb(0xF2F2F0); }
NSColor* NightMuted() { return theme::rgb(0xB5B8D0); }

// The land, read once: the app bundle's copy, else the source tree's (PORTAL_RESOURCE_ROOT). A file
// that is missing or wrong leaves the globe without land (the graticule and the pins still work).
const madoverse::Land& SharedLand() {
    static const madoverse::Land land = [] {
        NSString* bundled = [NSBundle.mainBundle pathForResource:@"ne_110m_land" ofType:@"json"];
        const std::string path = bundled ? Utf8(bundled) : std::string(PORTAL_RESOURCE_ROOT) + "/third_party/natural-earth/ne_110m_land.json";
        std::ifstream in(path, std::ios::binary);
        std::ostringstream all;
        all << in.rdbuf();
        try {
            return madoverse::parseLand(all.str());
        } catch (const std::exception& e) {
            NSLog(@"Madoverse: the globe's land is not available (%s): %s", path.c_str(), e.what());
            return madoverse::Land{};
        }
    }();
    return land;
}

CGPoint OnDisc(CGPoint centre, CGFloat radius, const std::array<double, 2>& p) {
    return CGPointMake(centre.x + CGFloat(p[0]) * radius, centre.y + CGFloat(p[1]) * radius);
}

// The earth on a disc (y up): the sphere's shading, the land, the graticule and the equator.
void DrawEarth(CGContextRef g, CGPoint c, CGFloat r, const madoverse::GlobeView& view) {
    const CGRect disc = CGRectMake(c.x - r, c.y - r, 2 * r, 2 * r);
    CGContextSaveGState(g);
    CGContextAddEllipseInRect(g, disc);
    CGContextClip(g);
    CGContextSetFillColorWithColor(g, Disc().CGColor);
    CGContextFillRect(g, disc);
    // The land: every ring in one path, filled even-odd (the one lake ring stays water).
    CGMutablePathRef land = CGPathCreateMutable();
    for (const auto& ring : SharedLand().rings) {
        const madoverse::DiscPath path = madoverse::globeRing(ring, view);
        if (path.size() < 3) continue;
        CGPathMoveToPoint(land, nullptr, OnDisc(c, r, path[0]).x, OnDisc(c, r, path[0]).y);
        for (size_t i = 1; i < path.size(); ++i) CGPathAddLineToPoint(land, nullptr, OnDisc(c, r, path[i]).x, OnDisc(c, r, path[i]).y);
        CGPathCloseSubpath(land);
    }
    CGContextAddPath(g, land);
    CGContextSetFillColorWithColor(g, Land().CGColor);
    CGContextEOFillPath(g);
    CGPathRelease(land);
    auto stroke = [&](const madoverse::DiscPath& path, NSColor* colour, CGFloat width) {
        if (path.size() < 2) return;
        CGContextBeginPath(g);
        CGContextMoveToPoint(g, OnDisc(c, r, path[0]).x, OnDisc(c, r, path[0]).y);
        for (size_t i = 1; i < path.size(); ++i) CGContextAddLineToPoint(g, OnDisc(c, r, path[i]).x, OnDisc(c, r, path[i]).y);
        CGContextSetStrokeColorWithColor(g, colour.CGColor);
        CGContextSetLineWidth(g, width);
        CGContextStrokePath(g);
    };
    for (const auto& run : madoverse::globeGraticule(view)) stroke(run, theme::rgb(0xC3C8F0, 0.32), 1);
    for (const auto& run : madoverse::globeEquator(view)) stroke(run, theme::rgb(0xC3C8F0, 0.6), 1.2);
    // The design's inner shading: dark to the lower right, a faint blue light to the upper left.
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    NSArray* dark = @[ (id)theme::rgb(0x000000, 0).CGColor, (id)theme::rgb(0x000000, 0.45).CGColor ];
    const CGFloat shadeStops[] = {0.55, 1}, glowStops[] = {0, 1};
    CGGradientRef shade = CGGradientCreateWithColors(space, (__bridge CFArrayRef)dark, shadeStops);
    CGContextDrawRadialGradient(g, shade, CGPointMake(c.x - r * 0.25, c.y + r * 0.2), 0, CGPointMake(c.x - r * 0.25, c.y + r * 0.2), r * 1.25, 0);
    CGGradientRelease(shade);
    NSArray* light = @[ (id)theme::rgb(0x7882FF, 0.18).CGColor, (id)theme::rgb(0x7882FF, 0).CGColor ];
    CGGradientRef glow = CGGradientCreateWithColors(space, (__bridge CFArrayRef)light, glowStops);
    CGContextDrawRadialGradient(g, glow, CGPointMake(c.x - r * 0.45, c.y + r * 0.45), 0, CGPointMake(c.x - r * 0.45, c.y + r * 0.45), r * 0.8, 0);
    CGGradientRelease(glow);
    CGColorSpaceRelease(space);
    CGContextRestoreGState(g);
}

// A pin (the design's): white, or the accent when chosen; bigger when chosen or under the pointer;
// fainter towards the edge of the globe.
void DrawPin(CGContextRef g, CGPoint p, double z, bool chosen, bool big) {
    const CGFloat size = big ? 14 : 9, ring = big ? 6 : 3;
    CGContextSaveGState(g);
    CGContextSetAlpha(g, CGFloat(0.4 + 0.6 * std::min(1.0, z)));
    CGContextSetShadowWithColor(g, CGSizeZero, 18, (chosen ? theme::accent() : theme::rgb(0xFFFFFF, 0.6)).CGColor);
    CGContextSetFillColorWithColor(g, theme::rgb(0xFFFFFF, 0.25).CGColor);
    CGContextFillEllipseInRect(g, CGRectMake(p.x - size / 2 - ring, p.y - size / 2 - ring, size + 2 * ring, size + 2 * ring));
    CGContextSetShadowWithColor(g, CGSizeZero, 0, nullptr);
    CGContextSetFillColorWithColor(g, (chosen ? theme::accent() : NSColor.whiteColor).CGColor);
    CGContextFillEllipseInRect(g, CGRectMake(p.x - size / 2, p.y - size / 2, size, size));
    CGContextRestoreGState(g);
}

std::optional<madoverse::LatLon> PlaceOf(NSDictionary* item) {
    if (![item[@"lat"] isKindOfClass:NSNumber.class] || ![item[@"lon"] isKindOfClass:NSNumber.class]) return std::nullopt;
    return madoverse::LatLon{Num(item[@"lat"], 0), Num(item[@"lon"], 0)};
}

NSString* SourceText(NSString* source) { return [source isEqualToString:@"manual"] ? @"手で指定" : @"作った風景の既定"; }

} // namespace

// One row of the places beside the globe: a dot, the title and the place; chosen, a faint ground.
@interface MVPlaceRow : NSView
@property(nonatomic, copy) void (^onPick)(void);
- (instancetype)initWithTitle:(NSString*)title place:(NSString*)place chosen:(BOOL)chosen;
@end
@implementation MVPlaceRow
- (instancetype)initWithTitle:(NSString*)title place:(NSString*)place chosen:(BOOL)chosen {
    if ((self = [super initWithFrame:NSZeroRect])) {
        self.wantsLayer = YES;
        self.layer.cornerRadius = 10;
        self.layer.backgroundColor = (chosen ? theme::rgb(0xFFFFFF, 0.1) : NSColor.clearColor).CGColor;
        NSView* dot = [[NSView alloc] init];
        dot.wantsLayer = YES;
        dot.layer.cornerRadius = 4;
        dot.layer.backgroundColor = (chosen ? theme::accent() : theme::rgb(0xFFFFFF, 0.4)).CGColor;
        [dot.widthAnchor constraintEqualToConstant:8].active = YES;
        [dot.heightAnchor constraintEqualToConstant:8].active = YES;
        NSTextField* name = ThemeLabel(theme::body(14), Night());
        name.stringValue = title;
        name.lineBreakMode = NSLineBreakByTruncatingTail;
        [name setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        [name setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSTextField* where = ThemeLabel(theme::mono(theme::kLabelSize), NightMuted());
        where.stringValue = place;
        NSStackView* line = Row(@[ dot, name, where ]);
        line.spacing = 14;
        line.edgeInsets = NSEdgeInsetsMake(0, 12, 0, 12);
        line.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:line];
        [NSLayoutConstraint activateConstraints:@[
            [line.leadingAnchor constraintEqualToAnchor:self.leadingAnchor], [line.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
            [line.centerYAnchor constraintEqualToAnchor:self.centerYAnchor], [self.heightAnchor constraintEqualToConstant:44]
        ]];
        self.accessibilityLabel = [NSString stringWithFormat:@"%@（%@）", title, place];
        self.accessibilityRole = NSAccessibilityButtonRole;
    }
    return self;
}
- (void)mouseUp:(NSEvent*)event {
    (void)event;
    if (self.onPick) self.onPick();
}
@end

@implementation MVGlobeLibraryView {
    NSArray<NSDictionary*>* _items;          // every scene shown: {key, title, line, image, active, lat, lon, source}
    std::vector<madoverse::LatLon> _places;  // the placed ones, in _placed's order
    NSArray<NSDictionary*>* _placed;
    NSString* _chosen;
    NSInteger _hover;
    madoverse::GlobeView _view, _target;
    BOOL _dragging, _moved;
    NSPoint _dragFrom;
    madoverse::GlobeView _dragStart;
    NSTimer* _timer;
    NSTrackingArea* _area;
    NSStackView *_rows, *_chips;
    NSView* _card;
    NSImageView* _cardImage;
    NSTextField *_cardTitle, *_cardLine, *_count;
    MVPillButton* _cardOpen;
    NSString* _rowsSignature;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _hover = -1;
        _view = _target = madoverse::GlobeView{24, 120};
        self.wantsLayer = YES;
        self.layer.backgroundColor = Sky().CGColor;
        // The words and the places on the left (IdeaGlobe.dc.html), smaller to fit the window.
        NSTextField* eyebrow = ThemeLabel(theme::mono(theme::kLabelSize), NightMuted());
        eyebrow.stringValue = @"地球儀から選ぶ";
        NSTextField* heading = [NSTextField labelWithAttributedString:theme::displayText(@"Travel\nby globe.", 44, Night(), -0.045)];
        heading.maximumNumberOfLines = 2;
        NSTextField* lead = Wrapping(@"風景を場所に置く。地球儀を回して、ひらきたい窓を選ぶ。", kLeftColumn - 24);
        lead.font = theme::body(13);
        lead.textColor = theme::rgb(0xC9CCE0);
        _count = ThemeLabel(theme::mono(theme::kLabelSize), NightMuted());
        NSStackView* words = [NSStackView stackViewWithViews:@[ eyebrow, heading, lead, _count ]];
        words.orientation = NSUserInterfaceLayoutOrientationVertical;
        words.alignment = NSLayoutAttributeLeading;
        words.spacing = 12;
        [words setCustomSpacing:18 afterView:lead];
        NSStackView* rows = nil;
        NSScrollView* rowsScroll = ScrollingStack(&rows);
        rows.spacing = 2;
        rows.edgeInsets = NSEdgeInsetsZero;
        _rows = rows;
        NSTextField* nowhere = ThemeLabel(theme::mono(theme::kLabelSize), NightMuted());
        nowhere.stringValue = @"場所のない風景";
        _chips = Row(@[]);
        _chips.spacing = 6;
        NSScrollView* chipsScroll = [[NSScrollView alloc] init];
        chipsScroll.drawsBackground = NO;
        chipsScroll.hasHorizontalScroller = NO;
        chipsScroll.documentView = _chips;
        _chips.translatesAutoresizingMaskIntoConstraints = NO;
        NSStackView* foot = [NSStackView stackViewWithViews:@[ nowhere, chipsScroll ]];
        foot.orientation = NSUserInterfaceLayoutOrientationVertical;
        foot.alignment = NSLayoutAttributeLeading;
        foot.spacing = 10;
        NSTextField* hint = ThemeLabel(theme::mono(theme::kLabelSize), NightMuted());
        hint.stringValue = @"ドラッグで回す · 点を押すとその場所へ";
        // The chosen scene's card, light over the night.
        _cardImage = [[NSImageView alloc] init];
        _cardImage.imageScaling = NSImageScaleProportionallyUpOrDown;
        _cardImage.wantsLayer = YES;
        _cardImage.layer.cornerRadius = 10;
        _cardImage.layer.masksToBounds = YES;
        [_cardImage.heightAnchor constraintEqualToConstant:140].active = YES;
        _cardTitle = ThemeLabel(theme::body(18, 700), theme::ink());
        _cardTitle.lineBreakMode = NSLineBreakByTruncatingTail;
        _cardLine = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
        __weak MVGlobeLibraryView* weakSelf = self;
        _cardOpen = Pill(@"この窓をひらく", MVPillPrimary, ^{
            MVGlobeLibraryView* s = weakSelf;
            if (s && s->_chosen && s.onOpen) s.onOpen(s->_chosen);
        });
        NSStackView* card = [NSStackView stackViewWithViews:@[ _cardImage, _cardTitle, _cardLine, _cardOpen ]];
        card.orientation = NSUserInterfaceLayoutOrientationVertical;
        card.alignment = NSLayoutAttributeLeading;
        card.spacing = 10;
        card.edgeInsets = NSEdgeInsetsMake(14, 14, 14, 14);
        card.wantsLayer = YES;
        card.layer.backgroundColor = theme::panel(0.97).CGColor;
        card.layer.cornerRadius = 20;
        card.layer.shadowColor = NSColor.blackColor.CGColor;
        card.layer.shadowOpacity = 0.35;
        card.layer.shadowRadius = 40;
        card.layer.shadowOffset = CGSizeMake(0, -20);
        for (NSView* v in @[ _cardImage, _cardTitle, _cardOpen ]) [v.widthAnchor constraintEqualToConstant:kCardWidth - 28].active = YES;
        card.hidden = YES;
        _card = card;
        for (NSView* v in @[ words, rowsScroll, foot, hint, card ]) {
            v.translatesAutoresizingMaskIntoConstraints = NO;
            [self addSubview:v];
        }
        [NSLayoutConstraint activateConstraints:@[
            [words.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:28], [words.topAnchor constraintEqualToAnchor:self.topAnchor constant:28],
            [words.widthAnchor constraintEqualToConstant:kLeftColumn - 28],
            [rowsScroll.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:16], [rowsScroll.topAnchor constraintEqualToAnchor:words.bottomAnchor constant:16],
            [rowsScroll.widthAnchor constraintEqualToConstant:kLeftColumn - 16], [rowsScroll.bottomAnchor constraintEqualToAnchor:foot.topAnchor constant:-16],
            [foot.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:28], [foot.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-24],
            [foot.widthAnchor constraintEqualToConstant:kLeftColumn - 28], [chipsScroll.widthAnchor constraintEqualToAnchor:foot.widthAnchor],
            [chipsScroll.heightAnchor constraintEqualToConstant:30], [_chips.heightAnchor constraintEqualToConstant:30],
            [hint.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-24], [hint.topAnchor constraintEqualToAnchor:self.topAnchor constant:24],
            [card.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-20], [card.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:-20],
            [card.widthAnchor constraintEqualToConstant:kCardWidth],
        ]];
    }
    return self;
}
- (BOOL)isFlipped {
    return NO; // the disc's y runs up
}
// Where the globe is: the right of the words, as large as the view lets it be.
- (CGPoint)centre {
    const NSRect b = self.bounds;
    const CGFloat left = std::min<CGFloat>(kLeftColumn, NSWidth(b) * 0.42);
    return CGPointMake(left + (NSWidth(b) - left) / 2, NSHeight(b) * 0.52);
}
- (CGFloat)radius {
    const NSRect b = self.bounds;
    const CGFloat left = std::min<CGFloat>(kLeftColumn, NSWidth(b) * 0.42);
    return std::max<CGFloat>(40, std::min((NSWidth(b) - left) * 0.42, NSHeight(b) * 0.4));
}

- (void)setPlaces:(NSArray<NSDictionary*>*)places chosen:(NSString*)chosen {
    _items = places;
    NSMutableArray* placed = [NSMutableArray array];
    _places.clear();
    for (NSDictionary* item in places)
        if (const auto p = PlaceOf(item)) {
            [placed addObject:item];
            _places.push_back(*p);
        }
    _placed = placed;
    if (_hover >= NSInteger(_places.size())) _hover = -1;
    [self choose:chosen turn:NO];
}
- (void)choose:(NSString*)key {
    [self choose:key turn:YES];
}
- (void)choose:(NSString*)key turn:(BOOL)turn {
    const BOOL changed = ![key ?: @"" isEqualToString:_chosen ?: @""];
    _chosen = key;
    NSDictionary* item = nil;
    for (NSDictionary* i in _items)
        if ([Str(i[@"key"]) isEqualToString:key ?: @""]) item = i;
    if (const auto p = item ? PlaceOf(item) : std::nullopt; p && (turn || changed)) {
        _target = madoverse::globeFocus(*p);
        if (NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) _view = _target;
    }
    [self renderRows];
    [self renderCard:item];
    self.needsDisplay = YES;
}
- (void)renderRows {
    NSMutableString* signature = [NSMutableString stringWithString:_chosen ?: @""];
    for (NSDictionary* i in _items) [signature appendFormat:@"|%@%@%@%@", Str(i[@"key"]), Str(i[@"title"]), i[@"lat"] ?: @"", i[@"lon"] ?: @""];
    if ([signature isEqualToString:_rowsSignature ?: @""]) return;
    _rowsSignature = signature;
    ClearStack(_rows);
    ClearStack(_chips);
    __weak MVGlobeLibraryView* weakSelf = self;
    NSUInteger placed = 0;
    for (NSDictionary* item in _items) {
        NSString* key = Str(item[@"key"]);
        void (^pick)(void) = ^{
            [weakSelf choose:key];
            if (weakSelf.onPick) weakSelf.onPick(key);
        };
        if (const auto p = PlaceOf(item)) {
            ++placed;
            MVPlaceRow* row = [[MVPlaceRow alloc] initWithTitle:Str(item[@"title"]) place:NS(madoverse::placeText(*p)) chosen:[key isEqualToString:_chosen ?: @""]];
            row.onPick = pick;
            [_rows addArrangedSubview:row];
            [row.widthAnchor constraintEqualToAnchor:_rows.widthAnchor].active = YES;
        } else {
            NSButton* chip = [NSButton buttonWithTitle:Str(item[@"title"]) target:nil action:nil];
            chip.bordered = NO;
            chip.wantsLayer = YES;
            chip.layer.cornerRadius = 15;
            chip.layer.borderWidth = 1;
            chip.layer.borderColor = ([key isEqualToString:_chosen ?: @""] ? theme::accent() : theme::rgb(0xFFFFFF, 0.2)).CGColor;
            chip.attributedTitle = [[NSAttributedString alloc]
                initWithString:[NSString stringWithFormat:@"  %@  ", Str(item[@"title"])]
                    attributes:@{NSFontAttributeName : theme::body(12), NSForegroundColorAttributeName : Night()}];
            [chip.heightAnchor constraintEqualToConstant:30].active = YES;
            OnAction(chip, pick);
            [_chips addArrangedSubview:chip];
        }
    }
    if (!_chips.arrangedSubviews.count) {
        NSTextField* none = ThemeLabel(theme::body(12), NightMuted());
        none.stringValue = @"なし";
        [_chips addArrangedSubview:none];
    }
    _count.stringValue = [NSString stringWithFormat:@"場所のある風景 %lu · 場所のない風景 %lu", (unsigned long)placed, (unsigned long)(_items.count - placed)];
}
- (void)renderCard:(NSDictionary*)item {
    _card.hidden = item == nil;
    if (!item) return;
    _cardImage.image = [item[@"image"] isKindOfClass:NSImage.class] ? item[@"image"] : SceneImage(nil, NSMakeSize(252, 140), 0);
    _cardTitle.stringValue = Str(item[@"title"]);
    const auto p = PlaceOf(item);
    _cardLine.stringValue = p ? [NSString stringWithFormat:@"%@ · 場所は%@", NS(madoverse::placeText(*p)), SourceText(Str(item[@"source"]))]
                              : @"場所がありません（右のパネルで置けます）";
    const BOOL active = Bool(item[@"active"]);
    _cardOpen.title = active ? @"窓に表示中" : @"この窓をひらく";
    _cardOpen.enabled = !active;
}

- (void)start {
    if (_timer) return;
    _timer = [NSTimer timerWithTimeInterval:kStepS target:self selector:@selector(step) userInfo:nil repeats:YES];
    _timer.tolerance = kStepS / 4;
    [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
}
- (void)stop {
    [_timer invalidate];
    _timer = nil;
}
- (void)step {
    const BOOL still = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
    if (!_dragging && _hover < 0 && !still) _target.lon0 = madoverse::wrapLongitude(_target.lon0 + madoverse::kGlobeSpinDegPerS * kStepS);
    _view = still ? _target : madoverse::globeStep(_view, _target, kEase);
    self.needsDisplay = YES;
}

- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    CGContextRef g = NSGraphicsContext.currentContext.CGContext;
    const NSRect b = self.bounds;
    CGContextSetFillColorWithColor(g, Sky().CGColor);
    CGContextFillRect(g, b);
    // A few still stars (the design's, without their twinkle) and the blurred accent light.
    for (int i = 0; i < 70; ++i) {
        const double a = std::sin(i * 12.9898) * 43758.5453, c = std::sin(i * 78.233) * 12345.678;
        const CGFloat x = CGFloat(a - std::floor(a)) * NSWidth(b), y = CGFloat(c - std::floor(c)) * NSHeight(b), r = 1 + i % 3;
        CGContextSetFillColorWithColor(g, theme::rgb(0xFFFFFF, 0.3 + 0.3 * std::sin(i * 1.7)).CGColor);
        CGContextFillEllipseInRect(g, CGRectMake(x, y, r, r));
    }
    const CGPoint c = [self centre];
    const CGFloat r = [self radius];
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    NSArray* glow = @[ (id)theme::accent(0.45).CGColor, (id)theme::accent(0).CGColor ];
    const CGFloat stops[] = {0, 1};
    CGGradientRef light = CGGradientCreateWithColors(space, (__bridge CFArrayRef)glow, stops);
    CGContextDrawRadialGradient(g, light, CGPointMake(c.x + r * 0.15, c.y), r * 0.6, CGPointMake(c.x + r * 0.15, c.y), r * 1.5, 0);
    CGGradientRelease(light);
    CGColorSpaceRelease(space);
    DrawEarth(g, c, r, _view);
    // The pins on the front; the chosen and the hovered one with its title.
    NSInteger chosen = -1;
    for (NSUInteger i = 0; i < _placed.count; ++i)
        if ([Str(_placed[i][@"key"]) isEqualToString:_chosen ?: @""]) chosen = NSInteger(i);
    for (int pass = 0; pass < 2; ++pass) // the chosen and the hovered ones last, above the others
        for (size_t i = 0; i < _places.size(); ++i) {
            const bool big = NSInteger(i) == chosen || NSInteger(i) == _hover;
            if (big != (pass == 1)) continue;
            const madoverse::DiscPoint d = madoverse::globeProject(_places[i], _view);
            if (d.z <= 0.02) continue;
            const CGPoint p = OnDisc(c, r, {d.x, d.y});
            DrawPin(g, p, d.z, NSInteger(i) == chosen, big);
            if (!big) continue;
            NSAttributedString* title = [[NSAttributedString alloc] initWithString:Str(_placed[i][@"title"])
                                                                        attributes:@{NSFontAttributeName : theme::body(12), NSForegroundColorAttributeName : theme::ink()}];
            const NSSize s = title.size;
            const NSRect pill = NSMakeRect(p.x + 18, p.y - (s.height + 8) / 2, s.width + 20, s.height + 8);
            [theme::rgb(0xFAFAF8, 0.95) setFill];
            [[NSBezierPath bezierPathWithRoundedRect:pill xRadius:NSHeight(pill) / 2 yRadius:NSHeight(pill) / 2] fill];
            [title drawAtPoint:NSMakePoint(NSMinX(pill) + 10, NSMinY(pill) + 4)];
        }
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
- (NSInteger)pinAt:(NSPoint)point {
    const CGPoint c = [self centre];
    const CGFloat r = [self radius];
    return madoverse::globeHit(_places, _view, (point.x - c.x) / r, (point.y - c.y) / r, kPinHit / r);
}
- (BOOL)onDisc:(NSPoint)point {
    const CGPoint c = [self centre];
    return std::hypot(point.x - c.x, point.y - c.y) <= [self radius];
}
- (void)mouseMoved:(NSEvent*)event {
    const NSInteger hover = [self pinAt:[self convertPoint:event.locationInWindow fromView:nil]];
    if (hover == _hover) return;
    _hover = hover;
    self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent*)event {
    (void)event;
    _hover = -1;
    self.needsDisplay = YES;
}
- (void)mouseDown:(NSEvent*)event {
    const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    _moved = NO;
    _dragging = [self onDisc:p];
    _dragFrom = p;
    _dragStart = _target;
    if (_dragging) [NSCursor.closedHandCursor push];
}
- (void)mouseDragged:(NSEvent*)event {
    if (!_dragging) return;
    const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    if (std::hypot(p.x - _dragFrom.x, p.y - _dragFrom.y) > 3) _moved = YES;
    _target = madoverse::globeDrag(_dragStart, p.x - _dragFrom.x, -(p.y - _dragFrom.y), [self radius]); // the drag's y runs down
    if (NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) _view = _target;
    self.needsDisplay = YES;
}
- (void)mouseUp:(NSEvent*)event {
    if (_dragging) [NSCursor pop];
    const BOOL click = !_moved;
    _dragging = NO;
    if (!click) return;
    const NSInteger pin = [self pinAt:[self convertPoint:event.locationInWindow fromView:nil]];
    if (pin < 0) return;
    NSString* key = Str(_placed[NSUInteger(pin)][@"key"]);
    [self choose:key];
    if (self.onPick) self.onPick(key);
}
@end

// The scene panel's small globe: drag it until the place is under the cross, then 「ここにする」.
@implementation MVGlobePicker {
    madoverse::GlobeView _view;
    std::optional<madoverse::LatLon> _place;
    NSPoint _dragFrom;
    madoverse::GlobeView _dragStart;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _view = madoverse::GlobeView{35, 135};
        self.wantsLayer = YES;
        self.layer.backgroundColor = Sky().CGColor;
        self.layer.cornerRadius = theme::kDetailPreviewRadius;
        self.accessibilityLabel = @"場所を選ぶ地球儀（ドラッグで回す）";
    }
    return self;
}
- (BOOL)isFlipped {
    return NO;
}
- (void)showPlace:(NSDictionary*)place {
    _place = PlaceOf(place);
    if (_place) _view = madoverse::GlobeView{std::max(-89.0, std::min(89.0, _place->lat)), _place->lon};
    self.needsDisplay = YES;
}
- (NSDictionary*)centre {
    const madoverse::LatLon p = madoverse::roundPlace({_view.lat0, madoverse::wrapLongitude(_view.lon0)});
    return @{@"lat" : @(p.lat), @"lon" : @(p.lon)};
}
- (CGFloat)radius {
    return std::max<CGFloat>(20, std::min(NSWidth(self.bounds), NSHeight(self.bounds)) / 2 - 8);
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    CGContextRef g = NSGraphicsContext.currentContext.CGContext;
    const CGPoint c = CGPointMake(NSMidX(self.bounds), NSMidY(self.bounds));
    const CGFloat r = [self radius];
    DrawEarth(g, c, r, _view);
    if (_place)
        if (const madoverse::DiscPoint d = madoverse::globeProject(*_place, _view); d.z > 0.02) DrawPin(g, OnDisc(c, r, {d.x, d.y}), d.z, true, false);
    // The cross: where 「ここにする」 puts the place.
    CGContextSetStrokeColorWithColor(g, theme::rgb(0xFFFFFF, 0.9).CGColor);
    CGContextSetLineWidth(g, 1.5);
    for (const CGFloat s : {-1.0, 1.0}) {
        CGContextMoveToPoint(g, c.x + s * 4, c.y);
        CGContextAddLineToPoint(g, c.x + s * 12, c.y);
        CGContextMoveToPoint(g, c.x, c.y + s * 4);
        CGContextAddLineToPoint(g, c.x, c.y + s * 12);
    }
    CGContextStrokePath(g);
}
- (void)mouseDown:(NSEvent*)event {
    _dragFrom = [self convertPoint:event.locationInWindow fromView:nil];
    _dragStart = _view;
    [NSCursor.closedHandCursor push];
}
- (void)mouseDragged:(NSEvent*)event {
    const NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    // Finer than the big globe (2.5 times its radius per degree), and all but the poles.
    _view = madoverse::globeDrag(_dragStart, p.x - _dragFrom.x, -(p.y - _dragFrom.y), [self radius] * 2.5, -89, 89);
    self.needsDisplay = YES;
    if (self.onTurn) self.onTurn();
}
- (void)mouseUp:(NSEvent*)event {
    (void)event;
    [NSCursor pop];
}
@end
