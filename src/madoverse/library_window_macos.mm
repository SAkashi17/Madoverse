// The library and import window of Madoverse.app (docs/madoverse/ui-design-brief.md 4.6, 4.8; the
// design files design/Library.dc.html and design/Import.dc.html), compiled with ARC. Three tabs:
//   - the library: a grid of the scenes with their numbers, filters, and the chosen scene's panel
//     (its picture, elements On/Off, show it, favourite, the trash);
//   - import in five steps: the material (its kind, motion and sound on or off), its rights, depth
//     (the Studio's stages and its questions), the preview (approve or discard), added;
//   - the trash: what the Studio deletes after 30 days, with a way back.
// What happens is the first version's (app-ui.md): double-click shows a scene, a dropped file goes to
// the Studio's import folder only after its rights confirmation (SPEC 15.5), then the import's
// progress, decisions, preview and approval. Like the rest of the app the window holds no logic of
// its own: the Window's /api/v1/scenes, thumbnails and activate, the Studio's library, items and jobs
// through the Window's relay, all with the session token (SPEC 7.2).
#import "madoverse/app_ui_shared_macos.h"

#import <QuartzCore/QuartzCore.h>

// a ?: b, the usual Objective-C fallback.
#pragma clang diagnostic ignored "-Wgnu-conditional-omitted-operand"

#include <cmath>

#include "madoverse/app_strip.hpp"
#include "madoverse/globe.hpp"

#pragma mark - controls

@implementation MVPillButton {
    NSTrackingArea* _area;
    BOOL _inside;
    CGFloat _height, _padding, _size;
}
+ (instancetype)pill:(NSString*)title style:(MVPillStyle)style {
    MVPillButton* b = [[MVPillButton alloc] initWithFrame:NSZeroRect];
    b.bordered = NO;
    b.wantsLayer = YES;
    b->_pillStyle = style;
    const BOOL big = style == MVPillPrimary || style == MVPillAccent || style == MVPillOutline;
    b->_height = big ? theme::kButtonHeight : theme::kTabHeight;
    b->_padding = big ? theme::kButtonPadding : style == MVPillTab ? theme::kTabPadding : theme::kFilterPadding;
    b->_size = big ? theme::kMenuTextSize : theme::kTabTextSize;
    [b.heightAnchor constraintEqualToConstant:b->_height].active = YES;
    b.title = title;
    return b;
}
- (NSSize)intrinsicContentSize {
    const NSSize s = self.attributedTitle.size;
    return NSMakeSize(std::ceil(s.width) + 2 * _padding, _height);
}
- (void)setTitle:(NSString*)title {
    [super setTitle:title];
    [self paint];
}
- (void)setChosen:(BOOL)chosen {
    _chosen = chosen;
    [self paint];
}
- (void)setEnabled:(BOOL)enabled {
    [super setEnabled:enabled];
    [self paint];
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_area) [self removeTrackingArea:_area];
    _area = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                         options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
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
- (void)paint {
    NSColor* ground = NSColor.clearColor;
    NSColor* text = theme::ink();
    NSColor* rim = nil;
    const BOOL hot = _inside && self.enabled;
    switch (self.pillStyle) {
    case MVPillTab:
        if (self.chosen) ground = theme::ink(), text = theme::panel(1);
        else if (hot) ground = theme::hover();
        break;
    case MVPillFilter:
        if (self.chosen) ground = theme::ink(), text = theme::panel(1);
        else {
            rim = theme::border();
            if (hot) ground = theme::hover();
        }
        break;
    case MVPillPrimary:
        ground = hot ? theme::inkHover() : theme::ink();
        text = theme::panel(1);
        break;
    case MVPillAccent:
        ground = hot ? theme::accentLight() : theme::accent();
        text = NSColor.whiteColor;
        break;
    case MVPillOutline:
        rim = theme::border();
        if (hot) ground = theme::hover();
        break;
    }
    if (!self.enabled) {
        ground = [ground colorWithAlphaComponent:ground.alphaComponent * 0.4];
        text = [text colorWithAlphaComponent:0.4];
    }
    NSMutableParagraphStyle* centred = [[NSMutableParagraphStyle alloc] init];
    centred.alignment = NSTextAlignmentCenter;
    self.attributedTitle = [[NSAttributedString alloc]
        initWithString:self.title ?: @""
            attributes:@{NSFontAttributeName : theme::body(_size), NSForegroundColorAttributeName : text, NSParagraphStyleAttributeName : centred}];
    self.layer.backgroundColor = ground.CGColor;
    self.layer.borderColor = rim.CGColor;
    self.layer.borderWidth = rim ? 1 : 0;
    self.layer.cornerRadius = _height / 2;
    [self invalidateIntrinsicContentSize];
}
@end

MVPillButton* Pill(NSString* title, MVPillStyle style, void (^action)(void)) {
    MVPillButton* b = [MVPillButton pill:title style:style];
    if (action) OnAction(b, action);
    return b;
}

// A text field in the design's look: white, a hairline border, corners 10, 44 pt high.
static NSView* Field(NSTextField* __strong* out, NSString* value, NSString* placeholder) {
    NSView* box = [[NSView alloc] init];
    box.wantsLayer = YES;
    box.layer.backgroundColor = NSColor.whiteColor.CGColor;
    box.layer.borderColor = theme::rgb(0x141414, 0.18).CGColor;
    box.layer.borderWidth = 1;
    box.layer.cornerRadius = theme::kFieldRadius;
    NSTextField* f = [NSTextField textFieldWithString:value ?: @""];
    f.bezeled = NO;
    f.drawsBackground = NO;
    f.focusRingType = NSFocusRingTypeNone;
    f.font = theme::body(theme::kLeadSize);
    f.textColor = theme::ink();
    f.placeholderString = placeholder;
    f.translatesAutoresizingMaskIntoConstraints = NO;
    [box addSubview:f];
    [NSLayoutConstraint activateConstraints:@[
        [box.heightAnchor constraintEqualToConstant:theme::kFieldHeight], [box.widthAnchor constraintEqualToConstant:theme::kFieldWidth],
        [f.leadingAnchor constraintEqualToAnchor:box.leadingAnchor constant:14], [f.trailingAnchor constraintEqualToAnchor:box.trailingAnchor constant:-14],
        [f.centerYAnchor constraintEqualToAnchor:box.centerYAnchor]
    ]];
    *out = f;
    return box;
}
// Pills of which one is chosen: chosen(value) when one is pressed. The pills find each other through
// their row, which the view tree holds (a block holding the array of its own pills would never go).
static NSStackView* Choice(NSArray<NSString*>* labels, NSArray* values, id chosenValue, void (^chosen)(id value)) {
    NSStackView* row = Row(@[]);
    row.spacing = theme::kFilterGap;
    __weak NSStackView* weakRow = row;
    for (NSUInteger i = 0; i < labels.count; ++i) {
        id value = values[i];
        MVPillButton* b = Pill(labels[i], MVPillFilter, nil);
        b.chosen = [value isEqual:chosenValue];
        __weak MVPillButton* weak = b;
        OnAction(b, ^{
            for (NSView* other in weakRow.arrangedSubviews)
                if ([other isKindOfClass:MVPillButton.class]) ((MVPillButton*)other).chosen = other == weak;
            if (chosen) chosen(value);
        });
        [row addArrangedSubview:b];
    }
    return row;
}

// A label over a field (撮影者・作者 ...).
static NSStackView* Labelled(NSString* label, NSView* field) {
    NSTextField* l = ThemeLabel(theme::body(theme::kTabTextSize), theme::textSecondary());
    l.stringValue = label;
    NSStackView* s = [NSStackView stackViewWithViews:@[ l, field ]];
    s.orientation = NSUserInterfaceLayoutOrientationVertical;
    s.alignment = NSLayoutAttributeLeading;
    s.spacing = theme::kButtonGap;
    return s;
}
static NSTextField* Mono(NSString* text, NSColor* colour) {
    NSTextField* l = ThemeLabel(theme::mono(theme::kLabelSize), colour ?: theme::textMuted());
    l.stringValue = text ?: @"";
    return l;
}
static NSTextField* Body(NSString* text, CGFloat size, int weight, NSColor* colour) {
    NSTextField* l = ThemeLabel(theme::body(size, weight), colour ?: theme::ink());
    l.stringValue = text ?: @"";
    return l;
}
static NSTextField* Heading(NSString* text, CGFloat size) {
    return [NSTextField labelWithAttributedString:theme::displayText(text, size, theme::ink(), theme::kPageHeadingTrackingEm)];
}
static NSView* Dot(NSColor* colour, CGFloat side) {
    NSView* d = [[NSView alloc] init];
    d.wantsLayer = YES;
    d.layer.cornerRadius = side / 2;
    d.layer.backgroundColor = colour.CGColor;
    [d.widthAnchor constraintEqualToConstant:side].active = YES;
    [d.heightAnchor constraintEqualToConstant:side].active = YES;
    return d;
}
// A horizontal bar of a height (1: a rule; the steps' and the progress's bars are 3).
static NSView* Bar(NSColor* colour, CGFloat height) {
    NSView* v = [[NSView alloc] init];
    v.wantsLayer = YES;
    v.layer.backgroundColor = colour.CGColor;
    v.layer.cornerRadius = height > 1 ? height / 2 : 0;
    [v.heightAnchor constraintEqualToConstant:height].active = YES;
    return v;
}
static NSView* Rule(NSColor* colour) {
    return Bar(colour, 1);
}
// A floating panel: the panel colour, corners 16, a soft hairline.
static NSView* Panel(NSView* content, CGFloat padding) {
    NSView* p = [[NSView alloc] init];
    p.wantsLayer = YES;
    p.layer.backgroundColor = theme::panel(1).CGColor;
    p.layer.cornerRadius = 16;
    p.layer.borderColor = theme::softHairline().CGColor;
    p.layer.borderWidth = 1;
    content.translatesAutoresizingMaskIntoConstraints = NO;
    [p addSubview:content];
    [NSLayoutConstraint activateConstraints:@[
        [content.leadingAnchor constraintEqualToAnchor:p.leadingAnchor constant:padding],
        [content.trailingAnchor constraintEqualToAnchor:p.trailingAnchor constant:-padding],
        [content.topAnchor constraintEqualToAnchor:p.topAnchor constant:padding], [content.bottomAnchor constraintEqualToAnchor:p.bottomAnchor constant:-padding]
    ]];
    return p;
}
// A picture in a rounded box, filled (the aspect kept, the edges cut).
static NSView* PictureView(NSImage* image, CGFloat radius) {
    NSView* v = [[NSView alloc] init];
    v.wantsLayer = YES;
    v.layer.cornerRadius = radius;
    v.layer.masksToBounds = YES;
    v.layer.contentsGravity = kCAGravityResizeAspectFill;
    v.layer.backgroundColor = theme::paperBlue().CGColor;
    v.layer.contents = LayerImage(image);
    return v;
}
static NSString* Two(NSInteger n) {
    return [NSString stringWithFormat:@"%02ld", (long)n];
}

#pragma mark - the drop area and the tiles

// Drop files here, or click to choose them (the last tile of the grid, the import's first step).
@interface MVDropView : NSView
@property(nonatomic, copy) void (^onFiles)(NSArray<NSURL*>*);
@property(nonatomic, copy) void (^onClick)(void);
@property(nonatomic) BOOL enabled;
@property(nonatomic) BOOL highlighted;
@property(nonatomic, strong) NSTextField* label;
@property(nonatomic, strong) NSTextField* hint;
@end

@implementation MVDropView
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _enabled = YES;
        [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
        NSImageView* plus = [NSImageView imageViewWithImage:Glyph(@"plus", 22)];
        plus.contentTintColor = theme::ink();
        _label = Body(@"写真・動画・パノラマをドロップ", theme::kMenuTextSize, 400, nil);
        _label.alignment = NSTextAlignmentCenter;
        _hint = Mono(@"jpg · png · heic · mp4 · mov", nil);
        _hint.alignment = NSTextAlignmentCenter;
        NSStackView* stack = [NSStackView stackViewWithViews:@[ plus, _label, _hint ]];
        stack.orientation = NSUserInterfaceLayoutOrientationVertical;
        stack.spacing = 10;
        stack.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:stack];
        [NSLayoutConstraint activateConstraints:@[
            [stack.centerXAnchor constraintEqualToAnchor:self.centerXAnchor], [stack.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
            [stack.widthAnchor constraintLessThanOrEqualToAnchor:self.widthAnchor constant:-32]
        ]];
    }
    return self;
}
- (void)drawRect:(NSRect)rect {
    (void)rect;
    NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 1, 1) xRadius:theme::kRadiusCard yRadius:theme::kRadiusCard];
    const CGFloat dash[] = {6, 4};
    [path setLineDash:dash count:2 phase:0];
    path.lineWidth = theme::kDropDash;
    if (self.highlighted) {
        [theme::accent(0.08) setFill];
        [path fill];
    }
    [(self.highlighted ? theme::accent() : self.enabled ? theme::dropBorder() : theme::hairline()) setStroke];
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
- (void)setEnabled:(BOOL)enabled {
    _enabled = enabled;
    self.label.textColor = enabled ? theme::ink() : theme::textMuted();
    [self setNeedsDisplay:YES];
}
@end

// One scene of the grid (Library.dc.html): the 4:3 picture with its number and the 表示中 chip, the
// ring outside it when chosen, the title and a monospaced line. It lifts under the pointer (not with
// reduced motion); a double click shows it.
@interface MVSceneTile : MVFlippedView
@property(nonatomic, copy) void (^onDoubleClick)(void);
@property(nonatomic, strong) NSView* ring;
@property(nonatomic, strong) NSView* picture;
@property(nonatomic, strong) NSTextField* number;
@property(nonatomic, strong) NSTextField* chip;
@property(nonatomic, strong) NSTextField* title;
@property(nonatomic, strong) NSTextField* line;
@property(nonatomic) CGFloat lift;
@end

@implementation MVSceneTile {
    NSTrackingArea* _area;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _ring = [[NSView alloc] init];
        _ring.wantsLayer = YES;
        _ring.layer.backgroundColor = theme::accent().CGColor;
        _ring.layer.cornerRadius = theme::kRadiusCard + theme::kTileRing;
        _ring.hidden = YES;
        _picture = PictureView(nil, theme::kRadiusCard);
        _number = [NSTextField labelWithString:@""];
        _chip = Mono(@"表示中", theme::ink());
        _chip.alignment = NSTextAlignmentCenter;
        _chip.wantsLayer = YES;
        _chip.drawsBackground = NO;
        _chip.layer.backgroundColor = theme::panel(1).CGColor;
        _chip.layer.cornerRadius = theme::kTileChipHeight / 2;
        _title = Body(@"", theme::kTileTitleSize, 500, nil);
        _line = Mono(@"", nil);
        for (NSView* v in @[ _ring, _picture, _title, _line ]) [self addSubview:v];
        [_picture addSubview:_number];
        [_picture addSubview:_chip];
    }
    return self;
}
- (void)layout {
    [super layout];
    const CGFloat w = NSWidth(self.bounds), r = theme::kTileRing;
    const CGFloat ph = std::round((w - 2 * r) * 3 / 4);
    const NSRect picture = NSMakeRect(r, r - self.lift, w - 2 * r, ph);
    self.picture.frame = picture;
    self.ring.frame = NSInsetRect(picture, -r, -r);
    const NSSize n = self.number.fittingSize;
    self.number.frame = NSMakeRect(14, NSHeight(picture) - 10 - n.height, n.width, n.height); // the picture's layer is not flipped
    const CGFloat cw = std::ceil(self.chip.fittingSize.width) + 2 * theme::kTileChipPadding;
    self.chip.frame = NSMakeRect(NSWidth(picture) - theme::kTileInset - cw, NSHeight(picture) - theme::kTileInset - theme::kTileChipHeight, cw,
                                 theme::kTileChipHeight);
    CGFloat y = r + ph + r + theme::kTileTextGap;
    const CGFloat th = self.title.fittingSize.height, lh = self.line.fittingSize.height;
    self.title.frame = NSMakeRect(2, y, w - 4, th);
    y += th + theme::kTileLineGap;
    self.line.frame = NSMakeRect(2, y, w - 4, lh);
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_area) [self removeTrackingArea:_area];
    _area = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                         options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
                                           owner:self
                                        userInfo:nil];
    [self addTrackingArea:_area];
}
- (void)liftTo:(CGFloat)lift {
    if (NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) lift = 0;
    if (lift == self.lift) return;
    self.lift = lift;
    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext* context) {
            context.duration = theme::kHoverS;
            context.allowsImplicitAnimation = YES;
            [self layoutSubtreeIfNeeded];
            [self setNeedsLayout:YES];
            [self layoutSubtreeIfNeeded];
        }
        completionHandler:nil];
}
- (void)mouseEntered:(NSEvent*)event {
    (void)event;
    [self liftTo:theme::kHoverLift];
}
- (void)mouseExited:(NSEvent*)event {
    (void)event;
    [self liftTo:0];
}
- (void)mouseDown:(NSEvent*)event {
    [super mouseDown:event];
    if (event.clickCount == 2 && self.onDoubleClick) self.onDoubleClick();
}
@end

@interface MVSceneItem : NSCollectionViewItem
@property(nonatomic, readonly) MVSceneTile* tile;
@end
@implementation MVSceneItem
- (void)loadView {
    self.view = [[MVSceneTile alloc] initWithFrame:NSMakeRect(0, 0, theme::kTileMinWidth, 240)];
}
- (MVSceneTile*)tile {
    return (MVSceneTile*)self.view;
}
- (void)setSelected:(BOOL)selected {
    [super setSelected:selected];
    self.tile.ring.hidden = !selected;
}
@end

@interface MVDropItem : NSCollectionViewItem
@property(nonatomic, readonly) MVDropView* drop;
@end
@implementation MVDropItem
- (void)loadView {
    self.view = [[MVDropView alloc] initWithFrame:NSMakeRect(0, 0, theme::kTileMinWidth, 180)];
}
- (MVDropView*)drop {
    return (MVDropView*)self.view;
}
@end

// A clickable row (a job beside the import): a faint ground when chosen or under the pointer.
@interface MVRowButton : NSView
@property(nonatomic, copy) void (^action)(void);
@property(nonatomic) BOOL chosen;
@end
@implementation MVRowButton {
    NSTrackingArea* _area;
    BOOL _inside;
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_area) [self removeTrackingArea:_area];
    _area = [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                         options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
                                           owner:self
                                        userInfo:nil];
    [self addTrackingArea:_area];
}
- (void)mouseEntered:(NSEvent*)event {
    (void)event;
    _inside = YES;
    [self setNeedsDisplay:YES];
}
- (void)mouseExited:(NSEvent*)event {
    (void)event;
    _inside = NO;
    [self setNeedsDisplay:YES];
}
- (void)drawRect:(NSRect)rect {
    (void)rect;
    if (!self.chosen && !_inside) return;
    [theme::hover() setFill];
    [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:theme::kMenuRowRadius yRadius:theme::kMenuRowRadius] fill];
}
- (void)mouseUp:(NSEvent*)event {
    (void)event;
    if (self.action) self.action();
}
@end

#pragma mark - the window

// The app's own look remembered (ui-design-brief.md 2: JSON, not NSUserDefaults):
// ~/Library/Application Support/Madoverse/app-ui.json.
static NSString* AppUIPath(void) {
    return [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support/Madoverse/app-ui.json"];
}
static NSDictionary* ReadAppUI(void) {
    NSData* data = [NSData dataWithContentsOfFile:AppUIPath()];
    id json = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    return Dict(json) ?: @{};
}
static void WriteAppUI(NSString* key, id value) {
    NSMutableDictionary* all = [ReadAppUI() mutableCopy];
    all[@"schema_version"] = @1;
    all[key] = value;
    NSData* data = [NSJSONSerialization dataWithJSONObject:all options:NSJSONWritingPrettyPrinted | NSJSONWritingSortedKeys error:nil];
    [NSFileManager.defaultManager createDirectoryAtPath:AppUIPath().stringByDeletingLastPathComponent withIntermediateDirectories:YES attributes:nil error:nil];
    [data writeToFile:AppUIPath() atomically:YES];
}

@interface MVLibraryController () <NSCollectionViewDataSource, NSCollectionViewDelegate, NSCollectionViewDelegateFlowLayout, NSWindowDelegate>
@property(nonatomic) NSInteger tab;
@property(nonatomic, strong) NSArray<MVPillButton*>* tabButtons;
@property(nonatomic, strong) NSTextField* countLine;
@property(nonatomic, strong) NSView* studioDot;
@property(nonatomic, strong) NSTextField* studioLabel;
@property(nonatomic, strong) NSTextField* message;
@property(nonatomic, strong) NSView* libraryPane;
@property(nonatomic, strong) NSView* importPane;
@property(nonatomic, strong) NSView* trashPane;
// The library.
@property(nonatomic) madoverse::LibraryFilter filter;
@property(nonatomic, strong) NSArray<MVPillButton*>* filterButtons;
@property(nonatomic, strong) NSCollectionView* collection;
@property(nonatomic, strong) NSScrollView* tilesScroll;
@property(nonatomic, strong) MVDepthLibraryView* depthView;
@property(nonatomic, strong) MVGlobeLibraryView* globeView;
@property(nonatomic, strong) NSArray<MVPillButton*>* viewButtons;
@property(nonatomic, copy) NSString* libraryView; // grid | depth | globe (app-ui.json)
@property(nonatomic, strong) MVGlobePicker* placePicker; // the scene panel's globe
@property(nonatomic, strong) NSTextField* placeUnder;     // the place under its cross
@property(nonatomic, strong) NSStackView* sceneDetail;
@property(nonatomic, strong) NSArray* scenes;     // the Window's /api/v1/scenes?all=1 (every mode's packs)
@property(nonatomic, copy) NSString* currentMode; // the experience mode shown now (the scenes list's "experience")
@property(nonatomic, strong) NSDictionary* pendingScene; // a pack of another mode: shown once its mode is (needsModeSwitch)
@property(nonatomic, strong) NSArray* shown;      // those the filter lets through
@property(nonatomic, strong) NSDictionary* studioPacks; // pack_id -> the Studio's library entry
@property(nonatomic, strong) NSDictionary* studioStatus;
@property(nonatomic) BOOL studioUp;
@property(nonatomic, copy) NSString* selectedKey;
@property(nonatomic, copy) NSString* detailKey;
@property(nonatomic, strong) NSArray* detailItems; // the chosen pack's elements
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSImage*>* thumbnails;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSNumber*>* thumbnailDark;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSNumber*>* thumbnailTries;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSArray*>* itemCounts; // key -> @[motion, sound]
// Import.
@property(nonatomic, strong) NSTextField* importHeadline;
@property(nonatomic, strong) NSStackView* steps;
@property(nonatomic, strong) NSStackView* importBody;
@property(nonatomic, strong) NSStackView* jobRows;
@property(nonatomic, strong) NSView* nowPicture;
@property(nonatomic, strong) NSTextField* nowTitle;
@property(nonatomic, strong) NSTextField* studioLine;
@property(nonatomic, strong) NSArray* jobs;
@property(nonatomic, copy) NSString* selectedJob; // @"": none chosen on purpose (another import)
@property(nonatomic, copy) NSString* importSignature;
@property(nonatomic, copy) NSString* jobsSignature;
@property(nonatomic, copy) NSString* previewPoint;
@property(nonatomic, strong) NSMutableArray<NSURL*>* pending; // files waiting for their rights confirmation
// The trash.
@property(nonatomic, strong) NSStackView* trashRows;
@property(nonatomic, copy) NSString* trashSignature;
@property(nonatomic, strong) NSTimer* timer;
@end

@implementation MVLibraryController

- (instancetype)initWithApi:(MVApi*)api {
    NSWindow* w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, theme::kWindowWidth, theme::kWindowHeight)
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable |
                                                        NSWindowStyleMaskMiniaturizable
                                                backing:NSBackingStoreBuffered
                                                  defer:YES];
    if ((self = [super initWithWindow:w])) {
        _api = api;
        _thumbnails = [NSMutableDictionary dictionary];
        _thumbnailDark = [NSMutableDictionary dictionary];
        _thumbnailTries = [NSMutableDictionary dictionary];
        _itemCounts = [NSMutableDictionary dictionary];
        _pending = [NSMutableArray array];
        _scenes = @[];
        _shown = @[];
        _jobs = @[];
        NSString* view = Str(ReadAppUI()[@"library_view"]);
        _libraryView = [view isEqualToString:@"depth"] || [view isEqualToString:@"globe"] ? view : @"grid";
        w.title = @"ライブラリと取込";
        w.titleVisibility = NSWindowTitleHidden;
        w.titlebarAppearsTransparent = YES;
        w.backgroundColor = theme::paper();
        w.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua]; // the design is light
        w.minSize = NSMakeSize(theme::kWindowMinWidth, theme::kWindowMinHeight);
        w.releasedWhenClosed = NO;
        w.delegate = self;
        [self build];
        [w center];
    }
    return self;
}

#pragma mark building

- (void)build {
    NSView* root = self.window.contentView;
    // The bar: the logo and the tabs; the count and the Studio's state on the right.
    NSTextField* logo = [NSTextField labelWithAttributedString:theme::displayText(@"Madoverse", theme::kLogoSize, theme::ink())];
    NSMutableArray* tabs = [NSMutableArray array];
    __weak MVLibraryController* weakSelf = self;
    NSArray* names = @[ @"ライブラリ", @"取込", @"ゴミ箱" ];
    for (NSUInteger i = 0; i < names.count; ++i)
        [tabs addObject:Pill(names[i], MVPillTab, ^{
                  [weakSelf showTab:NSInteger(i)];
              })];
    self.tabButtons = tabs;
    self.tabButtons.firstObject.chosen = YES;
    NSStackView* tabRow = Row(tabs);
    tabRow.spacing = theme::kTabGap;
    NSStackView* left = Row(@[ logo, tabRow ]);
    left.spacing = theme::kBarGap;
    self.message = Body(@"", theme::kTabTextSize, 400, theme::problemText());
    [self.message setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    self.countLine = Mono(@"", nil);
    self.studioDot = Dot(theme::dotOff(), theme::kMenuDot);
    self.studioLabel = Mono(@"Studio", nil);
    NSStackView* studio = Row(@[ self.studioDot, self.studioLabel ]);
    studio.spacing = theme::kCornerLineGap;
    NSStackView* right = Row(@[ self.message, self.countLine, studio ]);
    right.spacing = theme::kBarStateGap;
    NSView* bar = [[NSView alloc] init];
    for (NSView* v in @[ left, right ]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [bar addSubview:v];
    }
    bar.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:bar];
    [NSLayoutConstraint activateConstraints:@[
        [left.leadingAnchor constraintEqualToAnchor:bar.leadingAnchor], [left.centerYAnchor constraintEqualToAnchor:bar.centerYAnchor],
        [right.trailingAnchor constraintEqualToAnchor:bar.trailingAnchor], [right.centerYAnchor constraintEqualToAnchor:bar.centerYAnchor],
        [right.leadingAnchor constraintGreaterThanOrEqualToAnchor:left.trailingAnchor constant:16],
        [bar.heightAnchor constraintEqualToConstant:theme::kTabHeight],
        [bar.topAnchor constraintEqualToAnchor:root.topAnchor constant:theme::kPageTop / 2],
        [bar.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:theme::kPageSide],
        [bar.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-theme::kPageSide],
    ]];
    self.libraryPane = [self buildLibrary];
    self.importPane = [self buildImport];
    self.trashPane = [self buildTrash];
    for (NSView* pane in @[ self.libraryPane, self.importPane, self.trashPane ]) {
        pane.translatesAutoresizingMaskIntoConstraints = NO;
        [root addSubview:pane];
        [NSLayoutConstraint activateConstraints:@[
            [pane.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:theme::kPageSide],
            [pane.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-theme::kPageSide],
            [pane.topAnchor constraintEqualToAnchor:bar.bottomAnchor constant:theme::kHeadingTop],
            [pane.bottomAnchor constraintEqualToAnchor:root.bottomAnchor constant:-theme::kPageBottom],
        ]];
    }
}

// The eyebrow, the big heading and one line under it.
static NSStackView* Header(NSString* eyebrow, NSTextField* heading, NSString* lead) {
    NSMutableArray* views = [NSMutableArray arrayWithObjects:Mono(eyebrow, nil), heading, nil];
    if (lead.length) [views addObject:Body(lead, theme::kLeadSize, 400, theme::textSecondary())];
    NSStackView* s = [NSStackView stackViewWithViews:views];
    s.orientation = NSUserInterfaceLayoutOrientationVertical;
    s.alignment = NSLayoutAttributeLeading;
    s.spacing = theme::kEyebrowGap;
    ((NSTextField*)views[0]).font = theme::mono(theme::kEyebrowSize);
    return s;
}

- (NSView*)buildLibrary {
    NSView* pane = [[NSView alloc] init];
    NSStackView* header = Header(@"01 — ライブラリ", Heading(@"Library", theme::kHeadingSize), @"窓の向こうに置く風景。選ぶと、今の風景を止めずに差し替えます。");
    NSMutableArray* filters = [NSMutableArray array];
    __weak MVLibraryController* weakSelf = self;
    const struct {
        NSString* label;
        madoverse::LibraryFilter filter;
    } kinds[] = {{@"すべて", madoverse::LibraryFilter::all},       {@"窓", madoverse::LibraryFilter::window},
                 {@"立体視", madoverse::LibraryFilter::stereo},    {@"写真", madoverse::LibraryFilter::photos},
                 {@"お気に入り", madoverse::LibraryFilter::favourites}};
    for (const auto& k : kinds) {
        const madoverse::LibraryFilter f = k.filter;
        MVPillButton* b = Pill(k.label, MVPillFilter, ^{
            [weakSelf setFilter:f];
        });
        b.chosen = f == madoverse::LibraryFilter::all;
        [filters addObject:b];
    }
    self.filterButtons = filters;
    // The three views: the grid, the depth (LibraryDepth.dc.html) and the globe (IdeaGlobe.dc.html).
    NSStackView* views = Row(@[]);
    views.spacing = 3;
    views.edgeInsets = NSEdgeInsetsMake(3, 3, 3, 3);
    views.wantsLayer = YES;
    views.layer.backgroundColor = theme::hover().CGColor;
    views.layer.cornerRadius = (theme::kTabHeight + 6) / 2;
    NSMutableArray* viewButtons = [NSMutableArray array];
    for (NSString* v in @[ @"grid", @"depth", @"globe" ]) {
        MVPillButton* b = Pill(@{@"grid" : @"グリッド", @"depth" : @"奥行き", @"globe" : @"地球儀"}[v], MVPillTab, ^{
            [weakSelf setLibraryView:v remember:YES];
        });
        [viewButtons addObject:b];
        [views addArrangedSubview:b];
    }
    self.viewButtons = viewButtons;
    NSStackView* filterRow = Row([@[ views ] arrayByAddingObjectsFromArray:filters]);
    filterRow.spacing = theme::kFilterGap;
    [filterRow setCustomSpacing:theme::kBarStateGap afterView:views];
    // The grid.
    NSCollectionViewFlowLayout* layout = [[NSCollectionViewFlowLayout alloc] init];
    layout.minimumInteritemSpacing = theme::kTileGap;
    layout.minimumLineSpacing = theme::kTileGap;
    layout.sectionInset = NSEdgeInsetsMake(theme::kTileRing, 0, theme::kTileGap, 0);
    self.collection = [[NSCollectionView alloc] initWithFrame:NSMakeRect(0, 0, 700, 600)];
    self.collection.collectionViewLayout = layout;
    self.collection.dataSource = self;
    self.collection.delegate = self;
    self.collection.selectable = YES;
    self.collection.allowsMultipleSelection = NO;
    self.collection.backgroundColors = @[ NSColor.clearColor ];
    self.collection.autoresizingMask = NSViewWidthSizable;
    [self.collection registerClass:MVSceneItem.class forItemWithIdentifier:@"scene"];
    [self.collection registerClass:MVDropItem.class forItemWithIdentifier:@"drop"];
    NSScrollView* tiles = [[NSScrollView alloc] init];
    self.tilesScroll = tiles;
    tiles.documentView = self.collection;
    tiles.hasVerticalScroller = YES;
    tiles.drawsBackground = NO;
    tiles.automaticallyAdjustsContentInsets = NO;
    tiles.contentView.postsFrameChangedNotifications = YES;
    [NSNotificationCenter.defaultCenter addObserverForName:NSViewFrameDidChangeNotification
                                                    object:tiles.contentView
                                                     queue:NSOperationQueue.mainQueue
                                                usingBlock:^(NSNotification* note) {
                                                    (void)note;
                                                    [weakSelf.collection.collectionViewLayout invalidateLayout];
                                                }];
    // The chosen scene's panel.
    NSStackView* detail = nil;
    NSScrollView* detailScroll = ScrollingStack(&detail);
    detail.edgeInsets = NSEdgeInsetsZero;
    detail.spacing = theme::kDetailGap;
    self.sceneDetail = detail;
    NSView* panel = Panel(detailScroll, theme::kDetailPadding);
    // The depth view in the grid's place, the same panel beside it.
    self.depthView = [[MVDepthLibraryView alloc] initWithFrame:NSMakeRect(0, 0, 800, 600)];
    self.depthView.api = self.api;
    self.depthView.onPick = ^(NSString* key) {
        weakSelf.selectedKey = key;
        [weakSelf restoreSelection];
        [weakSelf renderSceneDetail:YES];
    };
    // The globe in the grid's place too: a pin, a row or a scene without a place shows in the panel.
    self.globeView = [[MVGlobeLibraryView alloc] initWithFrame:NSMakeRect(0, 0, 800, 600)];
    self.globeView.wantsLayer = YES;
    self.globeView.layer.cornerRadius = theme::kDetailPreviewRadius;
    self.globeView.layer.masksToBounds = YES;
    self.globeView.onPick = ^(NSString* key) {
        weakSelf.selectedKey = key;
        [weakSelf restoreSelection];
        [weakSelf renderSceneDetail:YES];
    };
    self.globeView.onOpen = ^(NSString* key) {
        for (NSDictionary* scene in weakSelf.scenes)
            if ([SceneKey(scene) isEqualToString:key]) [weakSelf activate:scene];
    };
    for (NSView* v in @[ header, filterRow, tiles, self.depthView, self.globeView, panel ]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [pane addSubview:v];
    }
    for (NSView* v in @[ self.depthView, self.globeView ])
        [NSLayoutConstraint activateConstraints:@[
            [v.leadingAnchor constraintEqualToAnchor:tiles.leadingAnchor], [v.trailingAnchor constraintEqualToAnchor:tiles.trailingAnchor],
            [v.topAnchor constraintEqualToAnchor:tiles.topAnchor], [v.bottomAnchor constraintEqualToAnchor:tiles.bottomAnchor],
        ]];
    [NSLayoutConstraint activateConstraints:@[
        [header.leadingAnchor constraintEqualToAnchor:pane.leadingAnchor], [header.topAnchor constraintEqualToAnchor:pane.topAnchor],
        [filterRow.trailingAnchor constraintEqualToAnchor:pane.trailingAnchor], [filterRow.bottomAnchor constraintEqualToAnchor:header.bottomAnchor],
        [filterRow.leadingAnchor constraintGreaterThanOrEqualToAnchor:header.trailingAnchor constant:24],
        [tiles.leadingAnchor constraintEqualToAnchor:pane.leadingAnchor], [tiles.topAnchor constraintEqualToAnchor:header.bottomAnchor constant:theme::kHeadingBottom],
        [tiles.bottomAnchor constraintEqualToAnchor:pane.bottomAnchor],
        [panel.leadingAnchor constraintEqualToAnchor:tiles.trailingAnchor constant:theme::kColumnGap],
        [panel.trailingAnchor constraintEqualToAnchor:pane.trailingAnchor], [panel.topAnchor constraintEqualToAnchor:tiles.topAnchor],
        [panel.bottomAnchor constraintLessThanOrEqualToAnchor:pane.bottomAnchor], [panel.widthAnchor constraintEqualToConstant:theme::kDetailWidth],
    ]];
    NSLayoutConstraint* fill = [panel.bottomAnchor constraintEqualToAnchor:pane.bottomAnchor];
    fill.priority = NSLayoutPriorityDefaultLow;
    fill.active = YES;
    return pane;
}

- (NSView*)buildImport {
    NSView* pane = [[NSView alloc] init];
    self.importHeadline = Heading(@"Drop.", theme::kHeadingSize);
    NSStackView* header = Header(@"02 — 取込", self.importHeadline, nil);
    self.steps = Row(@[]);
    self.steps.spacing = theme::kStepGap;
    self.steps.alignment = NSLayoutAttributeTop;
    // The main panel.
    NSStackView* body = nil;
    NSScrollView* bodyScroll = ScrollingStack(&body);
    body.edgeInsets = NSEdgeInsetsZero;
    body.spacing = theme::kPanelGap;
    self.importBody = body;
    NSView* panel = Panel(bodyScroll, theme::kPanelPadding);
    // Beside it: the window now (it does not stop during an import), the jobs, the Studio.
    self.nowPicture = PictureView(nil, theme::kDetailPreviewRadius);
    [self.nowPicture.heightAnchor constraintEqualToConstant:std::round((theme::kAsideWidth - 2 * theme::kDetailPadding) * 0.6)].active = YES;
    self.nowTitle = Body(@"", theme::kLeadSize, 500, nil);
    NSTextField* still = Wrapping(@"取込の間も、窓の風景・動き・音は止まりません。", theme::kAsideWidth - 2 * theme::kDetailPadding);
    still.font = theme::body(theme::kTabTextSize);
    still.textColor = theme::textMuted();
    NSStackView* now = [NSStackView stackViewWithViews:@[ Mono(@"いまの窓", nil), self.nowPicture, self.nowTitle, still ]];
    now.orientation = NSUserInterfaceLayoutOrientationVertical;
    now.alignment = NSLayoutAttributeLeading;
    now.spacing = theme::kButtonGap;
    [self.nowPicture.widthAnchor constraintEqualToAnchor:now.widthAnchor].active = YES;
    self.jobRows = [NSStackView stackViewWithViews:@[]];
    self.jobRows.orientation = NSUserInterfaceLayoutOrientationVertical;
    self.jobRows.alignment = NSLayoutAttributeLeading;
    self.jobRows.spacing = 2;
    self.studioLine = ThemeLabel(theme::mono(theme::kLabelSize), theme::textMuted());
    self.studioLine.maximumNumberOfLines = 3;
    self.studioLine.lineBreakMode = NSLineBreakByCharWrapping;
    self.studioLine.preferredMaxLayoutWidth = theme::kAsideWidth - 2 * theme::kDetailPadding;
    NSStackView* aside = [NSStackView stackViewWithViews:@[ now, Rule(theme::hairline()), Mono(@"取込の一覧", nil), self.jobRows, self.studioLine ]];
    aside.orientation = NSUserInterfaceLayoutOrientationVertical;
    aside.alignment = NSLayoutAttributeLeading;
    aside.spacing = theme::kKeysGap;
    for (NSView* v in aside.arrangedSubviews) [v.widthAnchor constraintEqualToAnchor:aside.widthAnchor].active = YES;
    NSView* asidePanel = Panel(aside, theme::kDetailPadding);
    for (NSView* v in @[ header, self.steps, panel, asidePanel ]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [pane addSubview:v];
    }
    [NSLayoutConstraint activateConstraints:@[
        [header.leadingAnchor constraintEqualToAnchor:pane.leadingAnchor], [header.topAnchor constraintEqualToAnchor:pane.topAnchor],
        [self.steps.trailingAnchor constraintEqualToAnchor:pane.trailingAnchor], [self.steps.bottomAnchor constraintEqualToAnchor:header.bottomAnchor],
        [panel.leadingAnchor constraintEqualToAnchor:pane.leadingAnchor], [panel.topAnchor constraintEqualToAnchor:header.bottomAnchor constant:theme::kHeadingBottom],
        [panel.bottomAnchor constraintEqualToAnchor:pane.bottomAnchor],
        [asidePanel.leadingAnchor constraintEqualToAnchor:panel.trailingAnchor constant:theme::kColumnGap],
        [asidePanel.trailingAnchor constraintEqualToAnchor:pane.trailingAnchor], [asidePanel.topAnchor constraintEqualToAnchor:panel.topAnchor],
        [asidePanel.widthAnchor constraintEqualToConstant:theme::kAsideWidth], [asidePanel.bottomAnchor constraintLessThanOrEqualToAnchor:pane.bottomAnchor],
    ]];
    return pane;
}

- (NSView*)buildTrash {
    NSView* pane = [[NSView alloc] init];
    NSStackView* header = Header(@"03 — ゴミ箱", Heading(@"Trash", theme::kHeadingSize), @"ゴミ箱の風景は30日たつとStudioが消します。窓に表示中の風景は消しません。");
    NSStackView* rows = nil;
    NSScrollView* scroll = ScrollingStack(&rows);
    rows.edgeInsets = NSEdgeInsetsZero;
    rows.spacing = 0;
    self.trashRows = rows;
    NSView* panel = Panel(scroll, theme::kDetailPadding);
    for (NSView* v in @[ header, panel ]) {
        v.translatesAutoresizingMaskIntoConstraints = NO;
        [pane addSubview:v];
    }
    [NSLayoutConstraint activateConstraints:@[
        [header.leadingAnchor constraintEqualToAnchor:pane.leadingAnchor], [header.topAnchor constraintEqualToAnchor:pane.topAnchor],
        [panel.leadingAnchor constraintEqualToAnchor:pane.leadingAnchor], [panel.trailingAnchor constraintEqualToAnchor:pane.trailingAnchor],
        [panel.topAnchor constraintEqualToAnchor:header.bottomAnchor constant:theme::kHeadingBottom], [panel.bottomAnchor constraintEqualToAnchor:pane.bottomAnchor],
    ]];
    return pane;
}

#pragma mark showing

- (void)say:(NSString*)text {
    self.message.stringValue = text ?: @"";
    NSString* shown = self.message.stringValue;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 6 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        if ([self.message.stringValue isEqualToString:shown]) self.message.stringValue = @"";
    });
}

- (void)showTab:(NSInteger)tab {
    [self showWindow:nil];
    self.tab = std::max<NSInteger>(0, std::min<NSInteger>(2, tab));
    for (NSUInteger i = 0; i < self.tabButtons.count; ++i) self.tabButtons[i].chosen = NSInteger(i) == self.tab;
    [self setLibraryView:self.libraryView remember:NO];
    self.libraryPane.hidden = self.tab != 0;
    self.importPane.hidden = self.tab != 1;
    self.trashPane.hidden = self.tab != 2;
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (!self.timer) {
        self.timer = [NSTimer scheduledTimerWithTimeInterval:1.5 target:self selector:@selector(refresh) userInfo:nil repeats:YES];
        self.timer.tolerance = 0.3;
    }
    self.importSignature = nil;
    [self refresh];
}
- (void)windowWillClose:(NSNotification*)note {
    (void)note;
    [self.depthView stop];
    [self.globeView stop];
    [self.timer invalidate];
    self.timer = nil;
    if (self.onClose) self.onClose();
}

#pragma mark refresh

- (void)refresh {
    if (!self.window.isVisible) return;
    __weak MVLibraryController* weakSelf = self;
    [self.api get:@"/api/v1/scenes?all=1"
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
                 [weakSelf renderTrash];
             }];
    if (self.tab == 1)
        [self.api get:@"/studio/api/v1/jobs?limit=50"
                 done:^(NSInteger status, id json, NSData* data) {
                     (void)data;
                     weakSelf.jobs = status == 200 ? Arr(Dict(json)[@"jobs"]) : @[];
                     [weakSelf jobsArrived];
                 }];
    else [self renderImport];
}

- (void)scenesArrived:(NSDictionary*)json {
    NSArray* scenes = Arr(json[@"scenes"]);
    self.currentMode = Str(json[@"experience"]);
    // A pack of another mode waits for its mode (activate:); once the Window shows that mode, show the pack.
    NSDictionary* pending = self.pendingScene;
    if (pending && [Str(pending[@"experience"]) isEqualToString:self.currentMode]) {
        self.pendingScene = nil;
        [self activate:pending];
    }
    BOOL same = scenes.count == self.scenes.count;
    for (NSUInteger i = 0; same && i < scenes.count; ++i)
        same = [SceneKey(scenes[i]) isEqualToString:SceneKey(self.scenes[i])] && Bool(scenes[i][@"active"]) == Bool(self.scenes[i][@"active"]) &&
               [Str(scenes[i][@"title"]) isEqualToString:Str(self.scenes[i][@"title"])] &&
               Bool(scenes[i][@"favorite"]) == Bool(self.scenes[i][@"favorite"]) && [scenes[i][@"place"] ?: NSNull.null isEqual:self.scenes[i][@"place"] ?: NSNull.null];
    self.scenes = scenes;
    int readable = 0;
    for (NSDictionary* s in scenes)
        if (!Bool(s[@"builtin"]) && !Str(s[@"problem"]).length) ++readable;
    self.countLine.stringValue = [NSString stringWithFormat:@"%@ 風景", Two(readable)];
    [self renderNow];
    if (same) return;
    [self applyFilter];
}

- (void)studioArrived {
    self.studioDot.layer.backgroundColor = (self.studioUp ? theme::accent() : theme::dotOff()).CGColor;
    self.studioLabel.stringValue = self.studioUp ? (self.tab == 1 ? @"Studio 稼働中 · 外部に送りません" : @"Studio 稼働中") : @"Studio 停止中";
    if (self.studioUp) {
        NSDictionary* lib = Dict(self.studioStatus[@"library"]);
        self.studioLine.stringValue = [NSString stringWithFormat:@"取込フォルダー %@\nライブラリ %.0f MB · 空き %.1f GB", Str(self.studioStatus[@"import_dir"]),
                                                                Num(lib[@"used_bytes"], 0) / 1048576.0, Num(lib[@"free_bytes"], 0) / 1073741824.0];
    } else
        self.studioLine.stringValue = @"Studioが止まっています。取込はできません（窓の表示・切替・追跡は使えます）。";
    [self.collection reloadData]; // the drop tile follows the Studio
    [self restoreSelection];
    [self renderImport];
}

#pragma mark the library

- (madoverse::LibraryRow)row:(NSDictionary*)scene {
    madoverse::LibraryRow r;
    r.builtin = Bool(scene[@"builtin"]);
    r.favourite = Bool(scene[@"favorite"]);
    r.origin = Utf8(Str(scene[@"origin"]));
    r.representation = Utf8(Str(scene[@"representation"]));
    r.mode = Utf8(Str(scene[@"experience"]));
    return r;
}
- (void)setFilter:(madoverse::LibraryFilter)filter {
    _filter = filter;
    const madoverse::LibraryFilter order[] = {madoverse::LibraryFilter::all, madoverse::LibraryFilter::window, madoverse::LibraryFilter::stereo,
                                              madoverse::LibraryFilter::photos, madoverse::LibraryFilter::favourites};
    const NSUInteger n = sizeof order / sizeof order[0];
    for (NSUInteger i = 0; i < self.filterButtons.count && i < n; ++i) self.filterButtons[i].chosen = order[i] == filter;
    [self applyFilter];
}
- (void)applyFilter {
    NSMutableArray* shown = [NSMutableArray array];
    for (NSDictionary* s in self.scenes)
        if (Dict(s) && madoverse::inLibraryFilter(self.filter, [self row:s])) [shown addObject:s];
    self.shown = shown;
    [self.collection reloadData];
    [self restoreSelection];
    [self renderSceneDetail:NO];
    [self feedDepth];
    [self feedGlobe];
}
// The grid, the depth or the globe (remembered in app-ui.json when the user chooses).
- (void)setLibraryView:(NSString*)view remember:(BOOL)remember {
    self.libraryView = [view isEqualToString:@"depth"] || [view isEqualToString:@"globe"] ? view : @"grid";
    const BOOL depth = [self.libraryView isEqualToString:@"depth"], globe = [self.libraryView isEqualToString:@"globe"];
    for (NSUInteger i = 0; i < self.viewButtons.count; ++i) self.viewButtons[i].chosen = i == (depth ? 1 : globe ? 2 : 0);
    self.tilesScroll.hidden = depth || globe;
    self.depthView.hidden = !depth;
    self.globeView.hidden = !globe;
    const BOOL showing = self.tab == 0 && self.window.isVisible;
    if (depth && showing) {
        [self feedDepth];
        [self.depthView start];
    } else
        [self.depthView stop];
    if (globe && showing) {
        [self feedGlobe];
        [self.globeView start];
    } else
        [self.globeView stop];
    if (remember) WriteAppUI(@"library_view", self.libraryView);
}
// The scenes the filter lets through at their places (the Window's /api/v1/scenes "place").
- (void)feedGlobe {
    if (!self.globeView || self.globeView.hidden) return;
    NSMutableArray* places = [NSMutableArray array];
    for (NSDictionary* s in self.shown) {
        if (!Dict(s) || Str(s[@"problem"]).length || Bool(s[@"builtin"])) continue;
        NSString* key = SceneKey(s);
        NSMutableDictionary* p = [@{@"key" : key, @"title" : SceneTitle(s), @"active" : @(Bool(s[@"active"]))} mutableCopy];
        NSDictionary* place = Dict(s[@"place"]);
        if ([place[@"lat"] isKindOfClass:NSNumber.class] && [place[@"lon"] isKindOfClass:NSNumber.class]) {
            p[@"lat"] = place[@"lat"];
            p[@"lon"] = place[@"lon"];
            p[@"source"] = Str(place[@"source"]);
        }
        if (self.thumbnails[key]) p[@"image"] = self.thumbnails[key];
        else [self fetchThumbnail:s];
        [places addObject:p];
    }
    [self.globeView setPlaces:places chosen:self.selectedKey];
}
// Every scene as a print; those the filter leaves out sink to the back.
- (void)feedDepth {
    if (!self.depthView || self.depthView.hidden) return;
    NSMutableArray* prints = [NSMutableArray array];
    for (NSDictionary* s in self.scenes) {
        if (!Dict(s) || Str(s[@"problem"]).length) continue;
        const NSInteger n = [self numberOf:s];
        NSString* key = SceneKey(s);
        NSMutableDictionary* p = [@{
            @"key" : key, @"pack_id" : Str(s[@"pack_id"]), @"title" : SceneTitle(s),
            @"line" : [NSString stringWithFormat:@"%@ · %@", n ? [@"#" stringByAppendingString:Two(n)] : @"#—", [self kindOf:s]],
            @"active" : @(Bool(s[@"active"])), @"in_filter" : @(madoverse::inLibraryFilter(self.filter, [self row:s])), @"new" : @NO
        } mutableCopy];
        if (self.thumbnails[key]) p[@"image"] = self.thumbnails[key];
        else if (!Bool(s[@"builtin"])) [self fetchThumbnail:s];
        [prints addObject:p];
    }
    [self.depthView setPrints:prints chosen:self.selectedKey];
}
// The number of a scene: its place among the scenes N/P step through (as the strip and the menu).
- (NSInteger)numberOf:(NSDictionary*)scene {
    NSInteger n = 0;
    for (NSDictionary* s in self.scenes) {
        if (Bool(s[@"builtin"]) || Str(s[@"problem"]).length) continue;
        ++n;
        if ([SceneKey(s) isEqualToString:SceneKey(scene)]) return n;
    }
    return 0;
}
- (NSString*)kindOf:(NSDictionary*)scene {
    // The Studio's words for an imported one, else the pack's mode (窓, 立体視: the scenes list's "experience").
    const std::string mode = madoverse::modeShortTitle(Utf8(Str(scene[@"experience"])));
    return NS(madoverse::sceneKind(Bool(scene[@"builtin"]), Utf8(Str(scene[@"origin"])), Utf8(Str(scene[@"representation"])), mode));
}
- (NSString*)lineOf:(NSDictionary*)scene {
    if (Str(scene[@"problem"]).length) return @"読めません";
    NSMutableArray* parts = [NSMutableArray arrayWithObject:[self kindOf:scene]];
    NSArray* counts = self.itemCounts[SceneKey(scene)];
    if (counts.count == 2) [parts addObjectsFromArray:@[ [@"動き " stringByAppendingString:Str(counts[0])], [@"音 " stringByAppendingString:Str(counts[1])] ]];
    else if (Str(scene[@"depth_level"]).length) [parts addObject:Str(scene[@"depth_level"])];
    return [parts componentsJoinedByString:@" · "];
}

- (NSInteger)collectionView:(NSCollectionView*)cv numberOfItemsInSection:(NSInteger)section {
    (void)cv;
    (void)section;
    return NSInteger(self.shown.count) + 1; // and the drop tile
}
- (NSSize)collectionView:(NSCollectionView*)cv layout:(NSCollectionViewLayout*)layout sizeForItemAtIndexPath:(NSIndexPath*)path {
    (void)layout;
    (void)path;
    const madoverse::TileGrid g = madoverse::tileGrid(NSWidth(cv.enclosingScrollView.contentView.bounds), theme::kTileMinWidth, theme::kTileGap);
    const CGFloat w = std::max<CGFloat>(g.tileWidth, 120);
    return NSMakeSize(w, std::round((w - 2 * theme::kTileRing) * 3 / 4) + 2 * theme::kTileRing + theme::kTileTextGap + theme::kTileTextHeight);
}
- (NSCollectionViewItem*)collectionView:(NSCollectionView*)cv itemForRepresentedObjectAtIndexPath:(NSIndexPath*)path {
    __weak MVLibraryController* weakSelf = self;
    if (NSUInteger(path.item) >= self.shown.count) {
        MVDropItem* item = [cv makeItemWithIdentifier:@"drop" forIndexPath:path];
        item.drop.enabled = self.studioUp;
        item.drop.label.stringValue = self.studioUp ? @"写真・動画・パノラマをドロップ" : @"Studioが止まっています";
        item.drop.onFiles = ^(NSArray<NSURL*>* urls) {
            [weakSelf importURLs:urls];
        };
        item.drop.onClick = ^{
            [weakSelf chooseFiles];
        };
        return item;
    }
    MVSceneItem* item = [cv makeItemWithIdentifier:@"scene" forIndexPath:path];
    NSDictionary* scene = self.shown[NSUInteger(path.item)];
    NSString* key = SceneKey(scene);
    MVSceneTile* t = item.tile;
    NSImage* image = self.thumbnails[key];
    t.picture.layer.contents = LayerImage(image ?: SceneImage(nil, NSMakeSize(240, 180), 0));
    const BOOL dark = image ? self.thumbnailDark[key].boolValue : NO;
    const NSInteger number = [self numberOf:scene];
    t.number.attributedStringValue = [[NSAttributedString alloc]
        initWithString:number ? Two(number) : @"—"
            attributes:@{NSFontAttributeName : [NSFont systemFontOfSize:theme::kTileNumberSize weight:NSFontWeightBold],
                         NSForegroundColorAttributeName : theme::sceneInk(dark)}];
    t.chip.hidden = !Bool(scene[@"active"]);
    t.title.stringValue = SceneTitle(scene);
    t.line.stringValue = [self lineOf:scene];
    t.onDoubleClick = ^{
        [weakSelf activate:scene];
    };
    t.needsLayout = YES;
    if (!image && !Bool(scene[@"builtin"]) && !Str(scene[@"problem"]).length) [self fetchThumbnail:scene];
    if ([Str(scene[@"origin"]) isEqualToString:@"imported"] && !self.itemCounts[key] && self.studioUp) [self fetchItemCounts:scene];
    return item;
}
- (void)collectionView:(NSCollectionView*)cv didSelectItemsAtIndexPaths:(NSSet<NSIndexPath*>*)paths {
    (void)cv;
    NSIndexPath* p = paths.anyObject;
    if (!p || NSUInteger(p.item) >= self.shown.count) return;
    self.selectedKey = SceneKey(self.shown[NSUInteger(p.item)]);
    [self.depthView choose:self.selectedKey];
    [self.globeView choose:self.selectedKey];
    [self renderSceneDetail:YES];
}
- (void)restoreSelection {
    for (NSUInteger i = 0; i < self.shown.count; ++i)
        if (self.selectedKey && [SceneKey(self.shown[i]) isEqualToString:self.selectedKey])
            self.collection.selectionIndexPaths = [NSSet setWithObject:[NSIndexPath indexPathForItem:NSInteger(i) inSection:0]];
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
                     if (image) {
                         s.thumbnails[key] = image;
                         s.thumbnailDark[key] = @(madoverse::isDarkScene(MeanLuma(image)));
                     }
                     s.thumbnailTries[key] = @(1000);
                     [s.collection reloadData];
                     [s restoreSelection];
                     [s feedDepth];
                     [s feedGlobe];
                     s.detailKey = nil;
                     [s renderSceneDetail:NO];
                     [s renderNow];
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
                 s.thumbnailTries[key] = @(1000); // cannot be made: keep the stand-in
             }];
}
// How many elements move and sound (imported photos: the Studio's list with the user's On/Off).
- (void)fetchItemCounts:(NSDictionary*)scene {
    NSString* key = SceneKey(scene);
    self.itemCounts[key] = @[];
    NSString* path = [NSString stringWithFormat:@"/studio/api/v1/library/%@/%@/items", Query(Str(scene[@"pack_id"])), Query(Str(scene[@"version"]))];
    __weak MVLibraryController* weakSelf = self;
    [self.api get:path
             done:^(NSInteger status, id json, NSData* data) {
                 (void)data;
                 MVLibraryController* s = weakSelf;
                 NSArray* items = Arr(Dict(json)[@"items"]);
                 if (status != 200 || !items.count) return;
                 int motion = 0, sound = 0;
                 for (id raw in items) {
                     NSDictionary* it = Dict(raw);
                     if (!Bool(it[@"enabled"])) continue;
                     motion += Arr(it[@"motion"]).count > 0;
                     sound += Arr(it[@"sound"]).count > 0;
                 }
                 s.itemCounts[key] = @[ @(motion), @(sound) ];
                 [s.collection reloadData];
                 [s restoreSelection];
             }];
}

- (NSDictionary*)selectedScene {
    for (NSDictionary* s in self.scenes)
        if ([SceneKey(s) isEqualToString:self.selectedKey ?: @""]) return s;
    return nil;
}

// The chosen scene: its picture, number and kind, title, source, elements, and what to do.
- (void)renderSceneDetail:(BOOL)selectionChanged {
    NSDictionary* scene = [self selectedScene];
    NSDictionary* pack = scene ? Dict(self.studioPacks[Str(scene[@"pack_id"])]) : nil;
    NSString* signature = scene ? [NSString stringWithFormat:@"%@|%d|%d|%d|%@|%ld|%d|%@", SceneKey(scene), Bool(scene[@"active"]), Bool(pack[@"favorite"]),
                                                             pack[@"trashed_at"] != nil && pack[@"trashed_at"] != NSNull.null, @(self.studioUp),
                                                             self.detailItems ? (long)self.detailItems.count : -1L, self.thumbnails[SceneKey(scene)] != nil,
                                                             Dict(scene[@"place"]) ?: @""]
                                : @"";
    if (!selectionChanged && [signature isEqualToString:self.detailKey ?: @""]) return;
    if (selectionChanged) self.detailItems = nil;
    self.detailKey = signature;
    NSStackView* d = self.sceneDetail;
    ClearStack(d);
    const CGFloat width = theme::kDetailWidth - 2 * theme::kDetailPadding;
    if (!scene) {
        [d addArrangedSubview:Wrapping(@"風景を選ぶと、ここに詳しい情報と操作が出ます。ダブルクリックで窓に表示します。", width)];
        ((NSTextField*)d.arrangedSubviews.lastObject).textColor = theme::textSecondary();
        return;
    }
    NSView* picture = PictureView(self.thumbnails[SceneKey(scene)] ?: SceneImage(nil, NSMakeSize(340, 220), 0), theme::kDetailPreviewRadius);
    [picture.widthAnchor constraintEqualToConstant:width].active = YES;
    [picture.heightAnchor constraintEqualToConstant:theme::kDetailPreview].active = YES;
    [d addArrangedSubview:picture];
    NSString* problem = Str(scene[@"problem"]);
    const NSInteger number = [self numberOf:scene];
    NSMutableArray* source = [NSMutableArray array];
    if (!Bool(scene[@"builtin"])) [source addObject:[NSString stringWithFormat:@"%@ · 版 %@", Str(scene[@"pack_id"]), Str(scene[@"version"])]];
    NSString* origin = @{@"authored" : @"作成", @"imported" : @"取込", @"generated" : @"生成"}[Str(scene[@"origin"])] ?: Str(scene[@"origin"]);
    if (origin.length) [source addObject:[@"出所 " stringByAppendingString:origin]];
    if (pack && Num(pack[@"size_bytes"], 0) > 0) [source addObject:[NSString stringWithFormat:@"%.0f MB", Num(pack[@"size_bytes"], 0) / 1048576.0]];
    NSTextField* title = Wrapping(SceneTitle(scene), width);
    title.font = theme::body(theme::kDetailTitleSize, 700);
    NSStackView* names = [NSStackView stackViewWithViews:@[
        Mono([NSString stringWithFormat:@"%@ · %@", number ? [@"#" stringByAppendingString:Two(number)] : @"#—", [self kindOf:scene]], nil), title,
        Mono(problem.length ? [@"読めません：" stringByAppendingString:problem] : [source componentsJoinedByString:@" · "], problem.length ? theme::problemText() : nil)
    ]];
    names.orientation = NSUserInterfaceLayoutOrientationVertical;
    names.alignment = NSLayoutAttributeLeading;
    names.spacing = theme::kCornerLineGap;
    [d addArrangedSubview:names];
    // Elements (SPEC 5.9): imported photos have them.
    const BOOL trashed = pack[@"trashed_at"] && pack[@"trashed_at"] != NSNull.null;
    if (!Bool(scene[@"builtin"]) && self.studioUp && pack) {
        NSStackView* list = [NSStackView stackViewWithViews:@[ Mono(@"要素 — 動きと音", nil), Rule(theme::hairline()) ]];
        list.orientation = NSUserInterfaceLayoutOrientationVertical;
        list.alignment = NSLayoutAttributeLeading;
        list.spacing = 0;
        [list setCustomSpacing:6 afterView:list.arrangedSubviews[0]];
        if (!self.detailItems) {
            [list addArrangedSubview:Body(@"読み込み中…", theme::kTabTextSize, 400, theme::textMuted())];
            [self fetchDetailItems:scene];
        } else if (!self.detailItems.count)
            [list addArrangedSubview:Wrapping(@"要素の一覧はありません（写真の取込で作られます）", width)];
        for (NSUInteger i = 0; i < self.detailItems.count; ++i) [list addArrangedSubview:[self elementRow:Dict(self.detailItems[i]) scene:scene width:width]];
        for (NSView* v in list.arrangedSubviews) [v.widthAnchor constraintLessThanOrEqualToConstant:width].active = YES;
        [d addArrangedSubview:list];
    }
    if (!Bool(scene[@"builtin"]) && !problem.length) [d addArrangedSubview:[self placeSection:scene pack:pack width:width]];
    // Show it, favourite, the trash.
    __weak MVLibraryController* weakSelf = self;
    MVPillButton* show = Pill(Bool(scene[@"active"]) ? @"窓に表示中" : @"窓に表示", MVPillPrimary, ^{
        [weakSelf activate:[weakSelf selectedScene]];
    });
    show.enabled = !problem.length && !Bool(scene[@"active"]);
    show.keyEquivalent = @"\r";
    [show setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSMutableArray* buttons = [NSMutableArray arrayWithObject:show];
    if (!Bool(scene[@"builtin"]) && self.studioUp && pack) {
        if (trashed) [buttons addObject:Pill(@"ゴミ箱から戻す", MVPillOutline, ^{
                          [weakSelf restore:Str(scene[@"pack_id"]) title:SceneTitle(scene)];
                      })];
        else {
            const BOOL favourite = Bool(pack[@"favorite"]);
            MVRoundButton* fav = RoundButton(favourite ? @"heart.fill" : @"heart", theme::kStripIcon, favourite ? @"お気に入りを外す" : @"お気に入り", self,
                                             @selector(toggleFavourite:));
            fav.rim = theme::border();
            fav.contentTintColor = favourite ? theme::accent() : theme::ink();
            MVRoundButton* trash = RoundButton(@"trash", theme::kStripIcon, @"ゴミ箱へ（30日後に削除）", self, @selector(toggleTrash:));
            trash.rim = theme::border();
            [buttons addObjectsFromArray:@[ fav, trash ]];
        }
    }
    NSStackView* row = Row(buttons);
    row.spacing = theme::kButtonGap;
    [row.widthAnchor constraintEqualToConstant:width].active = YES;
    [d addArrangedSubview:row];
    if (!Bool(scene[@"builtin"]) && (!self.studioUp || !pack)) {
        NSTextField* note = Wrapping(self.studioUp ? @"Studioのライブラリにない風景です" : @"お気に入り・ゴミ箱・要素の切替にはStudioが必要です", width);
        note.textColor = theme::textMuted();
        [d addArrangedSubview:note];
    }
}
// The place on the globe (ui-design-brief.md 6 C): where it is and why, and with the Studio, the small
// globe to move it (「ここにする」) or 「場所を消す」. Set by hand only, never from a photo.
- (NSView*)placeSection:(NSDictionary*)scene pack:(NSDictionary*)pack width:(CGFloat)width {
    NSDictionary* place = Dict(scene[@"place"]);
    const BOOL placed = [place[@"lat"] isKindOfClass:NSNumber.class] && [place[@"lon"] isKindOfClass:NSNumber.class];
    NSString* now = placed ? [NSString stringWithFormat:@"%@ · %@", NS(madoverse::placeText({Num(place[@"lat"], 0), Num(place[@"lon"], 0)})),
                                                       [Str(place[@"source"]) isEqualToString:@"manual"] ? @"手で指定" : @"作った風景の既定"]
                           : @"場所はありません（地球儀では「場所のない風景」）";
    NSStackView* box = [NSStackView stackViewWithViews:@[ Mono(@"場所 — 地球儀", nil), Rule(theme::hairline()), Body(now, theme::kMenuTextSize, 400, nil) ]];
    box.orientation = NSUserInterfaceLayoutOrientationVertical;
    box.alignment = NSLayoutAttributeLeading;
    box.spacing = 8;
    [box setCustomSpacing:6 afterView:box.arrangedSubviews[0]];
    const BOOL trashed = pack[@"trashed_at"] && pack[@"trashed_at"] != NSNull.null;
    if (!self.studioUp || !pack || trashed) {
        if (!trashed) [box addArrangedSubview:Body(@"場所を置くにはStudioが必要です", theme::kTabTextSize, 400, theme::textMuted())];
        return box;
    }
    MVGlobePicker* picker = [[MVGlobePicker alloc] initWithFrame:NSMakeRect(0, 0, width, theme::kPlacePicker)];
    [picker.widthAnchor constraintEqualToConstant:width].active = YES;
    [picker.heightAnchor constraintEqualToConstant:theme::kPlacePicker].active = YES;
    [picker showPlace:placed ? place : nil];
    self.placePicker = picker;
    self.placeUnder = Mono(@"", nil);
    __weak MVLibraryController* weakSelf = self;
    __weak MVGlobePicker* weakPicker = picker;
    picker.onTurn = ^{
        NSDictionary* c = [weakPicker centre];
        weakSelf.placeUnder.stringValue = [@"十字の下 · " stringByAppendingString:NS(madoverse::placeText({Num(c[@"lat"], 0), Num(c[@"lon"], 0)}))];
    };
    picker.onTurn();
    MVPillButton* here = Pill(@"ここにする", MVPillOutline, ^{
        [weakSelf setPlace:[weakPicker centre] scene:scene];
    });
    MVPillButton* clear = Pill(@"場所を消す", MVPillOutline, ^{
        [weakSelf setPlace:nil scene:scene];
    });
    clear.enabled = placed;
    NSStackView* buttons = Row(@[ here, clear ]);
    buttons.spacing = theme::kButtonGap;
    [box addArrangedSubview:picker];
    [box addArrangedSubview:self.placeUnder];
    [box addArrangedSubview:buttons];
    return box;
}
// Through the Studio, like the favourite (library.json "place"; null removes it). Not logged.
- (void)setPlace:(NSDictionary*)place scene:(NSDictionary*)scene {
    NSString* path = [NSString stringWithFormat:@"/studio/api/v1/library/%@/meta", Query(Str(scene[@"pack_id"]))];
    __weak MVLibraryController* weakSelf = self;
    [self.api post:path
              body:@{@"place" : place ?: NSNull.null}
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  [weakSelf say:status == 200 ? (place ? @"場所を置きました" : @"場所を消しました") : [@"できませんでした：" stringByAppendingString:Failure(status, json)]];
                  [weakSelf refresh];
              }];
}
- (NSView*)elementRow:(NSDictionary*)item scene:(NSDictionary*)scene width:(CGFloat)width {
    const BOOL moves = Arr(item[@"motion"]).count > 0, sounds = Arr(item[@"sound"]).count > 0;
    NSTextField* kind = Mono(moves && sounds ? @"動·音" : moves ? @"動き" : sounds ? @"音" : @"—", nil);
    [kind.widthAnchor constraintEqualToConstant:theme::kElementKindWidth].active = YES;
    NSTextField* name = Body(ItemText(item), theme::kMenuTextSize, 400, nil);
    [name setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [name setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    __weak MVLibraryController* weakSelf = self;
    NSString* itemId = Str(item[@"id"]);
    __block __weak MVSwitch* weakToggle = nil;
    MVSwitch* toggle = Switch(Bool(item[@"enabled"]), ItemText(item), ^(BOOL on) {
        [weakSelf setItem:itemId on:on scene:scene revert:weakToggle];
    });
    weakToggle = toggle;
    toggle.enabled = moves || sounds;
    NSStackView* row = Row(@[ kind, name, toggle ]);
    row.spacing = 10;
    [row.heightAnchor constraintGreaterThanOrEqualToConstant:theme::kElementRowHeight].active = YES;
    NSStackView* withRule = [NSStackView stackViewWithViews:@[ row, Rule(theme::softHairline()) ]];
    withRule.orientation = NSUserInterfaceLayoutOrientationVertical;
    withRule.spacing = 0;
    [row.widthAnchor constraintEqualToConstant:width].active = YES;
    return withRule;
}
- (void)fetchDetailItems:(NSDictionary*)scene {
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
}

- (void)activate:(NSDictionary*)scene {
    if (!scene || Str(scene[@"problem"]).length) return;
    // Another mode's pack: the Window refuses it (409) until that mode shows, so switch the mode first
    // (POST /api/v1/experience) and show the pack when the scenes list says the mode changed.
    NSString* packMode = Str(scene[@"experience"]);
    if (madoverse::needsModeSwitch(Utf8(self.currentMode ?: @""), Utf8(packMode))) {
        __weak MVLibraryController* weakSelf = self;
        NSString* word = NS(madoverse::modeShortTitle(Utf8(packMode)));
        [self.api post:@"/api/v1/experience"
                  body:@{@"mode" : packMode}
                  done:^(NSInteger status, id json, NSData* data) {
                      (void)data;
                      MVLibraryController* s = weakSelf;
                      if (status == 200 || status == 202) {
                          s.pendingScene = scene;
                          [s say:[NSString stringWithFormat:@"%@モードに切り替えてから %@ を出します", word, SceneTitle(scene)]];
                      } else {
                          NSString* reason = Str(Dict(json)[@"reason"]);
                          [s say:[NSString stringWithFormat:@"%@モードにできませんでした：%@", word, reason.length ? reason : Failure(status, json)]];
                      }
                      [s refresh];
                  }];
        return;
    }
    self.pendingScene = nil;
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
    if (!Dict(self.studioPacks[Str(scene[@"pack_id"])])) return;
    NSString* path = [NSString stringWithFormat:@"/studio/api/v1/library/%@/trash", Query(Str(scene[@"pack_id"]))];
    __weak MVLibraryController* weakSelf = self;
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = [NSString stringWithFormat:@"「%@」をゴミ箱へ移しますか？", SceneTitle(scene)];
    alert.informativeText = @"30日間はゴミ箱から戻せます。";
    [alert addButtonWithTitle:@"ゴミ箱へ"];
    [alert addButtonWithTitle:@"やめる"];
    [alert beginSheetModalForWindow:self.window
                  completionHandler:^(NSModalResponse r) {
                      if (r != NSAlertFirstButtonReturn) return;
                      [weakSelf.api post:path
                                    body:@{}
                                    done:^(NSInteger status, id json, NSData* data) {
                                        (void)data;
                                        [weakSelf say:status == 200 ? @"ゴミ箱へ移しました（30日後に消えます）"
                                                                    : [@"できませんでした：" stringByAppendingString:Failure(status, json)]];
                                        [weakSelf refresh];
                                    }];
                  }];
}
- (void)restore:(NSString*)packId title:(NSString*)title {
    NSString* path = [NSString stringWithFormat:@"/studio/api/v1/library/%@/restore", Query(packId)];
    __weak MVLibraryController* weakSelf = self;
    [self.api post:path
              body:@{}
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  [weakSelf say:status == 200 ? [NSString stringWithFormat:@"%@ をゴミ箱から戻しました", title]
                                              : [@"できませんでした：" stringByAppendingString:Failure(status, json)]];
                  weakSelf.trashSignature = nil;
                  [weakSelf refresh];
              }];
}
- (void)setItem:(NSString*)itemId on:(BOOL)on scene:(NSDictionary*)scene revert:(MVSwitch*)toggle {
    NSString* path = [NSString stringWithFormat:@"/studio/api/v1/library/%@/%@/items", Query(Str(scene[@"pack_id"])), Query(Str(scene[@"version"]))];
    __weak MVLibraryController* weakSelf = self;
    [self.api post:path
              body:@{itemId : @(on)}
              done:^(NSInteger status, id json, NSData* data) {
                  (void)data;
                  MVLibraryController* s = weakSelf;
                  if (status != 200) {
                      toggle.on = !on;
                      [s say:[@"切り替えられませんでした：" stringByAppendingString:Failure(status, json)]];
                      return;
                  }
                  s.detailItems = Arr(Dict(json)[@"items"]);
                  [s.itemCounts removeObjectForKey:SceneKey(scene)];
                  // Shown now: show it again so the change is seen and heard (SPEC 14.1).
                  if (Bool(scene[@"active"])) [s activate:scene];
              }];
}

#pragma mark the trash

- (void)renderTrash {
    NSMutableArray* trashed = [NSMutableArray array];
    for (NSString* packId in [self.studioPacks.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        NSDictionary* p = self.studioPacks[packId];
        if (p[@"trashed_at"] && p[@"trashed_at"] != NSNull.null) [trashed addObject:p];
    }
    NSMutableString* signature = [NSMutableString stringWithFormat:@"%d|", self.studioUp];
    for (NSDictionary* p in trashed) [signature appendFormat:@"%@@%@;", Str(p[@"pack_id"]), Str(p[@"trashed_at"])];
    if ([signature isEqualToString:self.trashSignature ?: @""]) return;
    self.trashSignature = signature;
    ClearStack(self.trashRows);
    if (!self.studioUp) {
        [self.trashRows addArrangedSubview:Body(@"Studioが止まっています。ゴミ箱を見るにはStudioが必要です。", theme::kLeadSize, 400, theme::textSecondary())];
        return;
    }
    if (!trashed.count) {
        [self.trashRows addArrangedSubview:Body(@"ゴミ箱は空です。", theme::kLeadSize, 400, theme::textSecondary())];
        return;
    }
    const double now = NSDate.date.timeIntervalSince1970;
    __weak MVLibraryController* weakSelf = self;
    for (NSDictionary* p in trashed) {
        const int days = madoverse::trashDaysLeft(madoverse::parseUtcSeconds(Utf8(Str(p[@"trashed_at"]))), now);
        NSStackView* names = [NSStackView stackViewWithViews:@[
            Body(Str(p[@"title"]).length ? Str(p[@"title"]) : Str(p[@"pack_id"]), theme::kLeadSize, 500, nil),
            Mono([NSString stringWithFormat:@"%@ · %@ · %@", Str(p[@"pack_id"]), Str(p[@"depth_level"]),
                                           days > 0 ? [NSString stringWithFormat:@"あと %d 日で消えます", days] : @"まもなく消えます"],
                 nil)
        ]];
        names.orientation = NSUserInterfaceLayoutOrientationVertical;
        names.alignment = NSLayoutAttributeLeading;
        names.spacing = theme::kTileLineGap;
        [names setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSString* packId = Str(p[@"pack_id"]), *title = Str(p[@"title"]);
        NSStackView* row = Row(@[ names, Pill(@"戻す", MVPillOutline, ^{
                                      [weakSelf restore:packId title:title];
                                  }) ]);
        [row.heightAnchor constraintGreaterThanOrEqualToConstant:64].active = YES;
        NSStackView* withRule = [NSStackView stackViewWithViews:@[ row, Rule(theme::softHairline()) ]];
        withRule.orientation = NSUserInterfaceLayoutOrientationVertical;
        withRule.spacing = 0;
        [self.trashRows addArrangedSubview:withRule];
        [withRule.widthAnchor constraintEqualToAnchor:self.trashRows.widthAnchor].active = YES;
        [row.widthAnchor constraintEqualToAnchor:withRule.widthAnchor].active = YES;
    }
}

#pragma mark import: files and rights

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
    if (self.tab != 1 || !self.window.isVisible) [self showTab:1];
    self.importSignature = nil;
    [self renderImport];
}
static BOOL IsImage(NSURL* file) {
    return [@[ @"jpg", @"jpeg", @"png", @"heic", @"heif", @"tif", @"tiff", @"webp" ] containsObject:file.pathExtension.lowercaseString];
}

// Steps 01 and 02 for the next file (SPEC 15.5: the rights are never skipped): what it is, its kind
// and whether motion and sound are added (photos), then the rights, the author, the terms.
- (void)buildRights:(NSURL*)file into:(NSStackView*)d {
    const BOOL image = IsImage(file);
    NSImage* picture = image ? [[NSImage alloc] initWithContentsOfURL:file] : nil;
    NSView* thumb = PictureView(picture ?: SceneImage(nil, NSMakeSize(240, 160), 0), theme::kDetailPreviewRadius);
    [thumb.widthAnchor constraintEqualToConstant:240].active = YES;
    [thumb.heightAnchor constraintEqualToConstant:160].active = YES;
    NSString* size = @"";
    if (picture) {
        NSImageRep* rep = picture.representations.firstObject;
        if (rep.pixelsWide > 0) size = [NSString stringWithFormat:@" · %ld × %ld", (long)rep.pixelsWide, (long)rep.pixelsHigh];
    }
    NSStackView* names = [NSStackView stackViewWithViews:@[
        Mono(self.pending.count > 1 ? [NSString stringWithFormat:@"ドロップされた素材（ほかに %lu 件）", (unsigned long)self.pending.count - 1] : @"ドロップされた素材", nil),
        Body(file.lastPathComponent, 20, 700, nil), Mono([(image ? @"写真" : @"動画") stringByAppendingString:size], nil)
    ]];
    names.orientation = NSUserInterfaceLayoutOrientationVertical;
    names.alignment = NSLayoutAttributeLeading;
    names.spacing = theme::kCornerLineGap;
    NSStackView* material = Row(@[ thumb, names ]);
    material.spacing = theme::kPanelGap;
    [d addArrangedSubview:material];
    // The photo's kind and motion (the Studio's params: projection, motion), and whether its depth is
    // estimated (photo_depth: the user, 2026-10-26, as it is by default).
    __block NSString* projection = nil;
    __block BOOL motion = YES;
    __block NSString* depth = @"flat";
    if (image) {
        NSStackView* depthRow = Choice(@[ @"そのまま（遠くの景色として）", @"奥行きを推定して立体に" ], @[ @"flat", @"estimated" ], @"flat", ^(id value) {
            depth = [value isKindOfClass:NSString.class] ? value : @"flat";
        });
        NSStackView* depthBox = [NSStackView stackViewWithViews:@[
            Body(@"見せ方", theme::kMenuTextSize, 500, nil), depthRow,
            Body(@"「そのまま」は奥行きを推定せず、写真を窓の遠くに置きます（普通の写真だけ。パノラマは奥行きを推定します）。", theme::kTabTextSize, 400,
                 theme::textMuted())
        ]];
        depthBox.orientation = NSUserInterfaceLayoutOrientationVertical;
        depthBox.alignment = NSLayoutAttributeLeading;
        depthBox.spacing = 10;
        [d addArrangedSubview:depthBox];
        NSStackView* kindRow = Choice(@[ @"自動", @"普通の写真", @"円筒パノラマ", @"360度" ], @[ NSNull.null, @"perspective", @"cylindrical", @"equirectangular" ],
                                      NSNull.null, ^(id value) {
                                          projection = [value isKindOfClass:NSString.class] ? value : nil;
                                      });
        NSStackView* kind = [NSStackView stackViewWithViews:@[ Body(@"写真の種類", theme::kMenuTextSize, 500, nil), kindRow ]];
        kind.orientation = NSUserInterfaceLayoutOrientationVertical;
        kind.alignment = NSLayoutAttributeLeading;
        kind.spacing = 10;
        [d addArrangedSubview:kind];
        NSStackView* words = [NSStackView stackViewWithViews:@[
            Body(@"動きと音を自動で付ける", theme::kMenuTextSize, 500, nil),
            Body(@"空・水・植物などを見つけて、雲の流れや水面の揺れ、環境音を割り当てます（奥行きを推定する時だけ）。", theme::kTabTextSize, 400, theme::textMuted())
        ]];
        words.orientation = NSUserInterfaceLayoutOrientationVertical;
        words.alignment = NSLayoutAttributeLeading;
        words.spacing = theme::kTileLineGap;
        [words setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSStackView* motionRow = Row(@[ words, Switch(YES, @"動きと音を自動で付ける", ^(BOOL on) {
                                            motion = on;
                                        }) ]);
        [d addArrangedSubview:Rule(theme::hairline())];
        [d addArrangedSubview:motionRow];
        [motionRow.widthAnchor constraintEqualToAnchor:d.widthAnchor].active = YES;
        [d addArrangedSubview:Rule(theme::hairline())];
    }
    // The rights.
    NSButton* confirmed = [NSButton checkboxWithTitle:@"" target:nil action:nil];
    confirmed.attributedTitle = [[NSAttributedString alloc] initWithString:@"自分で撮影した、または利用が許諾されている素材です"
                                                                attributes:@{NSFontAttributeName : theme::body(theme::kLeadSize), NSForegroundColorAttributeName : theme::ink()}];
    [d addArrangedSubview:confirmed];
    NSTextField* problem = Body(@"", theme::kTabTextSize, 400, theme::refusal());
    problem.hidden = YES;
    [d addArrangedSubview:problem];
    __block BOOL own = YES;
    NSTextField *author = nil, *license = nil, *url = nil, *title = nil;
    NSView* authorBox = Field(&author, NSFullUserName() ?: @"", @"あなたの名前");
    NSView* licenseBox = Field(&license, @"自分で撮影", @"例：自分で撮影、CC BY 4.0");
    NSView* urlBox = Field(&url, @"", @"https://…");
    NSView* titleBox = Field(&title, @"", file.lastPathComponent.stringByDeletingPathExtension);
    __weak NSTextField* weakLicense = license;
    [d addArrangedSubview:Choice(@[ @"自分で撮影した素材", @"利用の許諾を得た素材" ], @[ @YES, @NO ], @YES, ^(id value) {
           own = [value boolValue];
           if (own && !weakLicense.stringValue.length) weakLicense.stringValue = @"自分で撮影";
           if (!own && [weakLicense.stringValue isEqualToString:@"自分で撮影"]) weakLicense.stringValue = @"";
       })];
    for (NSView* v in @[ Labelled(@"撮影者・作者", authorBox), Labelled(@"利用条件", licenseBox), Labelled(@"出典のURL（任意）", urlBox),
                         Labelled(@"題名（任意）", titleBox) ])
        [d addArrangedSubview:v];
    NSTextField* why = Wrapping(@"自分で撮影した物か、利用の許諾がある物だけを取り込めます。作者と利用条件はパックの来歴に残ります。処理はこのMacの中だけで行い、外部に送りません。",
                                theme::kFieldWidth + 120);
    why.textColor = theme::textMuted();
    [d addArrangedSubview:why];
    __weak MVLibraryController* weakSelf = self;
    MVPillButton* back = Pill(@"戻る", MVPillOutline, ^{
        [weakSelf.pending removeObject:file];
        weakSelf.importSignature = nil;
        [weakSelf renderImport];
    });
    MVPillButton* go = Pill(@"取り込む", MVPillPrimary, nil);
    go.keyEquivalent = @"\r";
    OnAction(go, ^{
        NSString* (^trim)(NSTextField*) = ^NSString*(NSTextField* f) {
            return [f.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        };
        NSString *a = trim(author), *u = trim(url), *l = trim(license), *t = trim(title);
        NSString* refusal = confirmed.state != NSControlStateValueOn ? @"素材の権利を確かめて、上の項目にチェックを入れてください。"
                            : !a.length && !u.length                 ? @"撮影者・作者か出典のURLを入れてください。"
                            : !l.length                              ? @"利用条件を入れてください（自分で撮影した物なら「自分で撮影」）。"
                                                                     : nil;
        if (refusal) {
            problem.stringValue = refusal;
            problem.hidden = NO;
            return;
        }
        NSDictionary* rights = @{@"confirmed" : @YES, @"author" : a, @"url" : u, @"license" : l, @"origin" : own ? @"own_recording" : @"licensed"};
        NSMutableDictionary* params = [NSMutableDictionary dictionary];
        if (t.length) params[@"title"] = t;
        if (image && projection) params[@"projection"] = projection;
        if (image && !motion) params[@"motion"] = @NO;
        if (image) params[@"photo_depth"] = depth;
        [weakSelf.pending removeObject:file];
        [weakSelf startImport:file rights:rights params:params];
    });
    NSView* spacer = [[NSView alloc] init];
    [spacer setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* buttons = Row(@[ back, spacer, go ]);
    [d addArrangedSubview:buttons];
    [buttons.widthAnchor constraintEqualToAnchor:d.widthAnchor].active = YES;
    self.window.initialFirstResponder = author;
}

// The file goes into the Studio's import folder (a copy; the original stays), then the import starts.
- (void)startImport:(NSURL*)file rights:(NSDictionary*)rights params:(NSDictionary*)params {
    NSString* folder = Str(self.studioStatus[@"import_dir"]);
    if (!self.studioUp || !folder.length) {
        [self say:@"Studioが起動していないので取り込めません"];
        self.importSignature = nil;
        [self renderImport];
        return;
    }
    [self say:[NSString stringWithFormat:@"%@ を取込フォルダーへコピーしています…", file.lastPathComponent]];
    __weak MVLibraryController* weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSFileManager* fm = NSFileManager.defaultManager;
        [fm createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:nil];
        NSString *stem = file.lastPathComponent.stringByDeletingPathExtension, *ext = file.pathExtension;
        NSString* name = file.lastPathComponent;
        for (int k = 2; [fm fileExistsAtPath:[folder stringByAppendingPathComponent:name]]; ++k) name = [NSString stringWithFormat:@"%@ %d.%@", stem, k, ext];
        NSError* error = nil;
        const BOOL copied = [fm copyItemAtURL:file toURL:[NSURL fileURLWithPath:[folder stringByAppendingPathComponent:name]] error:&error];
        dispatch_async(dispatch_get_main_queue(), ^{
            MVLibraryController* s = weakSelf;
            if (!copied) {
                [s say:[@"コピーできませんでした：" stringByAppendingString:error.localizedDescription ?: @"?"]];
                s.importSignature = nil;
                [s renderImport];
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
                       s.importSignature = nil;
                       [s refresh];
                   }];
        });
    });
}

#pragma mark import: jobs and steps

- (NSDictionary*)job:(NSString*)jobId {
    for (NSDictionary* j in self.jobs)
        if ([Str(j[@"id"]) isEqualToString:jobId ?: @""]) return j;
    return nil;
}
- (void)jobsArrived {
    // Nothing chosen yet: the newest job that still wants something (running, a question, a preview).
    if (!self.selectedJob)
        for (NSDictionary* j in self.jobs)
            if ([@[ @"queued", @"running", @"suspended", @"needs_decision", @"preview_ready" ] containsObject:Str(j[@"state"])]) {
                self.selectedJob = Str(j[@"id"]);
                break;
            }
    [self renderJobRows];
    [self renderImport];
}
- (void)renderJobRows {
    NSMutableString* signature = [NSMutableString stringWithString:self.selectedJob ?: @""];
    for (NSDictionary* j in self.jobs) [signature appendFormat:@"|%@:%@:%@", Str(j[@"id"]), Str(j[@"state"]), Str(j[@"stage"])];
    if ([signature isEqualToString:self.jobsSignature ?: @""]) return;
    self.jobsSignature = signature;
    ClearStack(self.jobRows);
    if (!self.jobs.count) {
        [self.jobRows addArrangedSubview:Body(@"まだありません", theme::kTabTextSize, 400, theme::textMuted())];
        return;
    }
    __weak MVLibraryController* weakSelf = self;
    const CGFloat width = theme::kAsideWidth - 2 * theme::kDetailPadding;
    for (NSUInteger i = 0; i < self.jobs.count && i < 12; ++i) {
        NSDictionary* job = Dict(self.jobs[i]);
        NSString* state = StateLabels()[Str(job[@"state"])] ?: Str(job[@"state"]);
        NSString* stage = StageLabels()[Str(job[@"stage"])];
        if ([@[ @"running", @"suspended" ] containsObject:Str(job[@"state"])] && stage) state = [NSString stringWithFormat:@"%@ · %@", state, stage];
        NSTextField* name = Body(Str(Dict(job[@"source"])[@"name"]), theme::kTabTextSize, 500, nil);
        [name setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSStackView* lines = [NSStackView stackViewWithViews:@[ name, Mono(state, [Str(job[@"state"]) isEqualToString:@"failed"] ? theme::problemText() : nil) ]];
        lines.orientation = NSUserInterfaceLayoutOrientationVertical;
        lines.alignment = NSLayoutAttributeLeading;
        lines.spacing = 2;
        MVRowButton* row = [[MVRowButton alloc] init];
        row.chosen = [Str(job[@"id"]) isEqualToString:self.selectedJob ?: @""];
        lines.translatesAutoresizingMaskIntoConstraints = NO;
        [row addSubview:lines];
        [NSLayoutConstraint activateConstraints:@[
            [lines.leadingAnchor constraintEqualToAnchor:row.leadingAnchor constant:8], [lines.trailingAnchor constraintLessThanOrEqualToAnchor:row.trailingAnchor constant:-8],
            [lines.topAnchor constraintEqualToAnchor:row.topAnchor constant:6], [lines.bottomAnchor constraintEqualToAnchor:row.bottomAnchor constant:-6],
            [row.widthAnchor constraintEqualToConstant:width]
        ]];
        NSString* jobId = Str(job[@"id"]);
        row.action = ^{
            weakSelf.selectedJob = jobId;
            weakSelf.previewPoint = nil;
            weakSelf.jobsSignature = nil;
            [weakSelf renderJobRows];
            [weakSelf renderImport];
        };
        [self.jobRows addArrangedSubview:row];
    }
}

- (void)renderNow {
    NSDictionary* active = nil;
    for (NSDictionary* s in self.scenes)
        if (Bool(s[@"active"])) active = s;
    self.nowTitle.stringValue = active ? SceneTitle(active) : @"";
    NSImage* image = active ? self.thumbnails[SceneKey(active)] : nil;
    self.nowPicture.layer.contents = LayerImage(image ?: SceneImage(nil, NSMakeSize(260, 156), 0));
    if (active && !image && !Bool(active[@"builtin"])) [self fetchThumbnail:active];
}

- (void)renderSteps:(madoverse::ImportStep)step {
    ClearStack(self.steps);
    NSArray* labels = @[ @"素材", @"権利", @"奥行き化", @"プレビュー", @"登録" ];
    for (NSUInteger i = 0; i < labels.count; ++i) {
        const int n = int(i) + 1;
        NSView* bar = Bar(n <= int(step) ? theme::accent() : theme::rgb(0x141414, 0.1), theme::kStepBarHeight);
        NSTextField* label = Mono([NSString stringWithFormat:@"%@ %@", Two(n), labels[i]], n == int(step) ? theme::ink() : theme::textMuted());
        NSStackView* col = [NSStackView stackViewWithViews:@[ bar, label ]];
        col.orientation = NSUserInterfaceLayoutOrientationVertical;
        col.alignment = NSLayoutAttributeLeading;
        col.spacing = theme::kButtonGap;
        [col.widthAnchor constraintEqualToConstant:theme::kStepWidth].active = YES;
        [bar.widthAnchor constraintEqualToAnchor:col.widthAnchor].active = YES;
        [self.steps addArrangedSubview:col];
    }
}

// The import tab: the step from what is going on, rebuilt only when that changes (the rights form
// keeps what is typed in it).
- (void)renderImport {
    if (self.tab != 1) return;
    NSURL* file = self.pending.firstObject;
    NSDictionary* job = file ? nil : [self job:self.selectedJob];
    NSString* state = Str(job[@"state"]);
    const madoverse::ImportStep step = madoverse::importStep(file != nil, Utf8(state));
    NSString* signature = [NSString stringWithFormat:@"%d|%@|%@|%@|%@|%@|%d|%@", int(step), file.path ?: @"", Str(job[@"id"]), state, Str(job[@"stage"]),
                                                     Str(job[@"updated_at"]), self.studioUp, self.previewPoint ?: @""];
    if ([signature isEqualToString:self.importSignature ?: @""]) return;
    self.importSignature = signature;
    self.importHeadline.attributedStringValue = theme::displayText(NS(madoverse::importHeadline(step)), theme::kHeadingSize, theme::ink(), -0.04);
    [self renderSteps:step];
    NSStackView* d = self.importBody;
    ClearStack(d);
    switch (step) {
    case madoverse::ImportStep::drop: [self buildDrop:d]; break;
    case madoverse::ImportStep::rights: [self buildRights:file into:d]; break;
    case madoverse::ImportStep::depth: [self buildDepth:job into:d]; break;
    case madoverse::ImportStep::look: [self buildLook:job into:d]; break;
    case madoverse::ImportStep::added: [self buildAdded:job into:d]; break;
    }
}

- (void)buildDrop:(NSStackView*)d {
    MVDropView* drop = [[MVDropView alloc] initWithFrame:NSZeroRect];
    drop.enabled = self.studioUp;
    drop.label.stringValue = self.studioUp ? @"写真・動画・パノラマをここにドロップ（クリックで選ぶ）" : @"Studioが止まっているので、取込はできません";
    __weak MVLibraryController* weakSelf = self;
    drop.onFiles = ^(NSArray<NSURL*>* urls) {
        [weakSelf importURLs:urls];
    };
    drop.onClick = ^{
        [weakSelf chooseFiles];
    };
    [drop.heightAnchor constraintEqualToConstant:260].active = YES;
    [d addArrangedSubview:drop];
    [drop.widthAnchor constraintEqualToAnchor:d.widthAnchor].active = YES;
    NSTextField* note = Wrapping(@"ドロップした素材は取込フォルダーにコピーされ（元のファイルはそのまま）、権利を確かめてから取込が始まります。"
                                 @"Dockのアイコンへのドロップも同じです。",
                                 theme::kFieldWidth + 160);
    note.textColor = theme::textMuted();
    [d addArrangedSubview:note];
}

// Step 03: the Studio's stages, its question when it has one, or why it stopped.
- (void)buildDepth:(NSDictionary*)job into:(NSStackView*)d {
    NSString* state = Str(job[@"state"]);
    const madoverse::StageProgress p = madoverse::importStageProgress(Utf8(Str(job[@"stage"])), Utf8(state));
    NSTextField* big = [NSTextField labelWithAttributedString:theme::displayText([NSString stringWithFormat:@"%d / %d", p.index, p.count], theme::kBigNumberSize,
                                                                                 theme::ink(), -0.03)];
    NSStackView* top = Row(@[ big, Mono(@"このMacの中で処理しています", nil) ]);
    top.alignment = NSLayoutAttributeLastBaseline;
    top.spacing = theme::kPanelGap;
    [d addArrangedSubview:Body(Str(Dict(job[@"source"])[@"name"]), 20, 700, nil)];
    [d addArrangedSubview:top];
    NSView* track = Bar(theme::rgb(0x141414, 0.1), theme::kStepBarHeight);
    NSView* fill = [[NSView alloc] init];
    fill.wantsLayer = YES;
    fill.layer.backgroundColor = theme::accent().CGColor;
    fill.layer.cornerRadius = theme::kStepBarHeight / 2;
    fill.translatesAutoresizingMaskIntoConstraints = NO;
    [track addSubview:fill];
    [NSLayoutConstraint activateConstraints:@[
        [fill.leadingAnchor constraintEqualToAnchor:track.leadingAnchor], [fill.topAnchor constraintEqualToAnchor:track.topAnchor],
        [fill.bottomAnchor constraintEqualToAnchor:track.bottomAnchor],
    ]];
    if (p.index > 0 && p.count > 0) [fill.widthAnchor constraintEqualToAnchor:track.widthAnchor multiplier:CGFloat(p.index) / p.count].active = YES;
    else [fill.widthAnchor constraintEqualToConstant:0].active = YES;
    [d addArrangedSubview:track];
    [track.widthAnchor constraintEqualToAnchor:d.widthAnchor].active = YES;
    // The stages.
    NSArray* stages = @[ @"I1", @"I2", @"I3", @"I4", @"I5", @"I7" ];
    NSStackView* list = [NSStackView stackViewWithViews:@[]];
    list.orientation = NSUserInterfaceLayoutOrientationVertical;
    list.spacing = 0;
    const BOOL stopped = [@[ @"failed", @"cancelled", @"rejected", @"expired" ] containsObject:state];
    for (NSUInteger i = 0; i < stages.count; ++i) {
        const int n = int(i) + 1;
        NSString* what = n < p.index ? @"済み" : n == p.index ? (stopped ? @"止まりました" : [state isEqualToString:@"needs_decision"] ? @"確認が必要" : @"処理中") : @"待ち";
        NSColor* dot = n < p.index ? theme::ink() : n == p.index ? (stopped ? theme::problemDot() : theme::accent()) : theme::rgb(0x141414, 0.15);
        NSTextField* label = Body(StageLabels()[stages[i]], theme::kMenuTextSize, 400, n <= p.index ? theme::ink() : theme::textMuted());
        [label setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSStackView* stateRow = Row(@[ Dot(dot, theme::kMenuDot), Mono(what, nil) ]);
        stateRow.spacing = theme::kButtonGap;
        NSStackView* row = Row(@[ Mono(Two(n), nil), label, stateRow ]);
        row.spacing = 14;
        [row.heightAnchor constraintEqualToConstant:theme::kStageRowHeight].active = YES;
        [list addArrangedSubview:row];
        [list addArrangedSubview:Rule(theme::softHairline())];
        [row.widthAnchor constraintEqualToAnchor:list.widthAnchor].active = YES;
    }
    [d addArrangedSubview:list];
    [list.widthAnchor constraintEqualToAnchor:d.widthAnchor].active = YES;
    if ([state isEqualToString:@"needs_decision"]) [self addDecision:job to:d];
    __weak MVLibraryController* weakSelf = self;
    NSString* jobId = Str(job[@"id"]);
    if (stopped) {
        NSString* why = [NSString stringWithFormat:@"%@%@", StateLabels()[state] ?: state, Str(job[@"reason"]).length ? [@"：" stringByAppendingString:Str(job[@"reason"])] : @""];
        NSTextField* reason = Wrapping(why, theme::kFieldWidth + 160);
        reason.textColor = theme::problemText();
        [d addArrangedSubview:reason];
        [d addArrangedSubview:Pill(@"もう1枚取り込む", MVPillPrimary, ^{
               [weakSelf anotherImport];
           })];
    } else
        [d addArrangedSubview:Pill(@"取消", MVPillOutline, ^{
               [weakSelf postJob:jobId action:@"cancel" body:nil done:nil];
           })];
}

// What the import asks (the loop, the front of a 360 video, a photo's kind, failed image checks,
// a planar D0 or a new start: SPEC 14.5), inside step 03.
- (void)addDecision:(NSDictionary*)job to:(NSStackView*)d {
    NSDictionary* decision = Dict(job[@"decision"]);
    NSTextField* message = Wrapping(Str(decision[@"message"]), theme::kFieldWidth + 160);
    message.font = theme::body(theme::kLeadSize, 500);
    [d addArrangedSubview:message];
    NSMutableDictionary* values = [NSMutableDictionary dictionary];
    NSMutableDictionary* texts = [NSMutableDictionary dictionary];
    NSDictionary* choices = Dict(decision[@"choices"]);
    for (id f in Arr(decision[@"fields"])) {
        NSString* field = Str(f);
        id value = Dict(decision[@"defaults"])[field];
        NSView* input = nil;
        if (Arr(choices[field]).count) {
            NSMutableArray *labels = [NSMutableArray array], *options = [NSMutableArray array];
            for (id c in Arr(choices[field])) {
                [options addObject:Str(c)];
                [labels addObject:ChoiceLabels()[Str(c)] ?: Str(c)];
                if ([Str(c) isEqualToString:Str(value)]) values[field] = Str(c);
            }
            input = Choice(labels, options, Str(value), ^(id choice) {
                values[field] = choice;
            });
        } else {
            NSTextField* text = nil;
            input = Field(&text, value ? Str(value) : @"", @"");
            texts[field] = text;
        }
        [d addArrangedSubview:Labelled(FieldLabels()[field] ?: field, input)];
    }
    for (NSDictionary* c in Arr(decision[@"checks"]))
        [d addArrangedSubview:Mono([NSString stringWithFormat:@"%@：%.3g（基準 %@）", Str(c[@"name"]), Num(c[@"value"], 0), Str(c[@"threshold"])], nil)];
    __weak MVLibraryController* weakSelf = self;
    NSString* jobId = Str(job[@"id"]);
    [d addArrangedSubview:Pill(@"この内容で続ける", MVPillPrimary, ^{
           NSMutableDictionary* body = [values mutableCopy];
           for (NSString* field in texts)
               if ([texts[field] stringValue].length) body[field] = @([texts[field] stringValue].doubleValue);
           [weakSelf postJob:jobId action:@"decision" body:body done:nil];
       })];
}

// Step 04: the preview from the points the Studio rendered, the quality, the elements found, and
// approve (it is then shown) or discard.
- (void)buildLook:(NSDictionary*)job into:(NSStackView*)d {
    NSDictionary* r = Dict(job[@"result"]);
    NSString* jobId = Str(job[@"id"]);
    NSArray* points = Arr(Dict(r[@"previews"])[@"p7"]);
    NSDictionary* point = nil;
    for (NSDictionary* p in points)
        if ([Str(p[@"name"]) isEqualToString:self.previewPoint ?: @"center"]) point = p;
    if (!point && points.count) point = Dict(points[0]);
    NSView* picture = PictureView(nil, theme::kRadiusCard);
    [picture.heightAnchor constraintEqualToConstant:theme::kPreviewHeight].active = YES;
    [d addArrangedSubview:Mono([NSString stringWithFormat:@"プレビュー · %@（%@）", Str(r[@"title"]), Str(r[@"depth_level"])], nil)];
    [d addArrangedSubview:picture];
    [picture.widthAnchor constraintEqualToAnchor:d.widthAnchor].active = YES;
    if (point && Arr(point[@"surfaces"]).count) {
        NSString* path = [NSString stringWithFormat:@"/studio/api/v1/jobs/%@/preview/p7/%@/%@.png", Query(jobId), Query(Str(point[@"name"])),
                                                    Query(Str(Arr(point[@"surfaces"])[0]))];
        [self.api get:path
                 done:^(NSInteger status, id json, NSData* data) {
                     (void)json;
                     if (status == 200) picture.layer.contents = LayerImage([[NSImage alloc] initWithData:data]);
                 }];
    }
    // The viewpoints rendered (the eye points P7): choose one to look from there.
    if (points.count > 1) {
        NSDictionary* names = @{@"center" : @"中央", @"left" : @"左", @"right" : @"右", @"up" : @"上", @"down" : @"下", @"near" : @"近く", @"far" : @"遠く"};
        NSMutableArray* pills = [NSMutableArray array];
        __weak MVLibraryController* weakSelf = self;
        for (NSDictionary* p in points) {
            NSString* name = Str(Dict(p)[@"name"]);
            MVPillButton* b = Pill(names[name] ?: name, MVPillFilter, ^{
                weakSelf.previewPoint = name;
                [weakSelf renderImport];
            });
            b.chosen = [name isEqualToString:Str(point[@"name"])];
            [pills addObject:b];
        }
        NSStackView* row = Row(pills);
        row.spacing = theme::kFilterGap;
        [d addArrangedSubview:Labelled(@"視点", row)];
    }
    NSDictionary* q = Dict(r[@"quality"]);
    NSMutableArray* lines = [NSMutableArray array];
    if (q[@"coverage_ratio"])
        [lines addObject:[NSString stringWithFormat:@"被覆率 %.0f%%（視差あり %.0f%%）", 100 * Num(q[@"coverage_ratio"], 0), 100 * Num(q[@"parallax_coverage_ratio"], 0)]];
    if (r[@"hfov_deg"]) [lines addObject:[NSString stringWithFormat:@"水平画角 %.1f°", Num(r[@"hfov_deg"], 0)]];
    if (r[@"loop_s"]) [lines addObject:[NSString stringWithFormat:@"ループ %.1f 秒", Num(r[@"loop_s"], 0)]];
    if (lines.count) [d addArrangedSubview:Mono([lines componentsJoinedByString:@" · "], nil)];
    NSArray* items = Arr(r[@"scene_items"]);
    if (items.count) {
        NSStackView* list = [NSStackView stackViewWithViews:@[ Mono(@"見つけた要素", nil) ]];
        list.orientation = NSUserInterfaceLayoutOrientationVertical;
        list.alignment = NSLayoutAttributeLeading;
        list.spacing = 0;
        for (NSDictionary* it in items) {
            NSDictionary* item = Dict(it);
            NSTextField* name = Body(ItemText(item), theme::kMenuTextSize, 400, nil);
            [name setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
            [name setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
            __weak MVLibraryController* weakSelf = self;
            NSString* itemId = Str(item[@"id"]);
            __block __weak MVSwitch* weakToggle = nil;
            MVSwitch* toggle = Switch(Bool(item[@"enabled"]), ItemText(item), ^(BOOL on) {
                [weakSelf postJob:jobId
                           action:@"items"
                             body:@{itemId : @(on)}
                             done:^(BOOL ok) {
                                 if (!ok) weakToggle.on = !on;
                             }];
            });
            weakToggle = toggle;
            toggle.enabled = Arr(item[@"motion"]).count + Arr(item[@"sound"]).count > 0;
            NSStackView* row = Row(@[ name, toggle ]);
            [row.heightAnchor constraintEqualToConstant:theme::kElementRowHeight].active = YES;
            [list addArrangedSubview:row];
            [list addArrangedSubview:Rule(theme::softHairline())];
            [row.widthAnchor constraintEqualToAnchor:list.widthAnchor].active = YES;
        }
        [d addArrangedSubview:list];
        [list.widthAnchor constraintEqualToAnchor:d.widthAnchor].active = YES;
    }
    __weak MVLibraryController* weakSelf = self;
    MVPillButton* discard = Pill(@"破棄", MVPillOutline, ^{
        [weakSelf postJob:jobId action:@"discard" body:nil done:nil];
    });
    MVPillButton* approve = Pill(@"承認して窓に表示", MVPillAccent, ^{
        [weakSelf postJob:jobId action:@"approve" body:nil done:nil];
    });
    approve.keyEquivalent = @"\r";
    NSView* spacer = [[NSView alloc] init];
    [spacer setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* buttons = Row(@[ discard, spacer, approve ]);
    [d addArrangedSubview:buttons];
    [buttons.widthAnchor constraintEqualToAnchor:d.widthAnchor].active = YES;
}

// Step 05: added. Whether it is on the window now comes from the scenes list.
- (void)buildAdded:(NSDictionary*)job into:(NSStackView*)d {
    NSDictionary* r = Dict(job[@"result"]);
    NSDictionary* scene = nil;
    for (NSDictionary* s in self.scenes)
        if ([Str(s[@"pack_id"]) isEqualToString:Str(r[@"pack_id"])]) scene = s;
    const NSInteger number = scene ? [self numberOf:scene] : 0;
    [d addArrangedSubview:Mono([NSString stringWithFormat:@"%@ · %@ · %@", number ? [@"#" stringByAppendingString:Two(number)] : @"#—", scene ? [self kindOf:scene] : @"登録済み",
                                                         Str(r[@"depth_level"])],
                               nil)];
    NSTextField* title = [NSTextField wrappingLabelWithString:@""];
    title.attributedStringValue = theme::displayText(Str(r[@"title"]).length ? Str(r[@"title"]) : Str(r[@"pack_id"]), theme::kAddedTitleSize, theme::ink(), -0.035);
    title.preferredMaxLayoutWidth = theme::kFieldWidth + 200;
    [d addArrangedSubview:title];
    const BOOL active = Bool(scene[@"active"]);
    [d addArrangedSubview:Body(active ? @"ライブラリに登録し、窓をこの風景に差し替えました。" : @"ライブラリに登録しました。", theme::kLeadSize, 400, theme::textSecondary())];
    __weak MVLibraryController* weakSelf = self;
    NSMutableArray* buttons = [NSMutableArray arrayWithObject:Pill(@"ライブラリへ", MVPillPrimary, ^{
                                                  if (scene) weakSelf.selectedKey = SceneKey(scene);
                                                  [weakSelf showTab:0];
                                                  [weakSelf restoreSelection];
                                                  [weakSelf renderSceneDetail:YES];
                                              })];
    if (scene && !active) [buttons addObject:Pill(@"窓に表示", MVPillOutline, ^{
                                   [weakSelf activate:scene];
                               })];
    [buttons addObject:Pill(@"もう1枚取り込む", MVPillOutline, ^{
                 [weakSelf anotherImport];
             })];
    NSStackView* row = Row(buttons);
    row.spacing = theme::kButtonGap;
    [d addArrangedSubview:row];
}

- (void)anotherImport {
    self.selectedJob = @""; // none on purpose: the drop step, not the newest job
    self.previewPoint = nil;
    self.jobsSignature = nil;
    self.importSignature = nil;
    [self renderJobRows];
    [self renderImport];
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
                  if (![action isEqualToString:@"items"]) s.importSignature = nil;
                  [s refresh];
              }];
}

@end
