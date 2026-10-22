#pragma once

// The design's theme for the app's own screens on macOS (docs/madoverse/ui-design-brief.md chapter
// 3; the design files docs/madoverse/design/*.dc.html, Main.dc.html for the window and its strip):
// colours, type, corner radii, motion and the window's measures in one place. app_ui_macos.mm takes
// every design value from here. Objective-C++ only (AppKit).
//
// Type (D1, the default until the user decides otherwise): the system's faces stand in for the
// design's. Inter Tight 800 -> SF Pro Display Heavy (the system font at NSFontWeightHeavy, its
// tracking tightened), IBM Plex Mono -> SF Mono (monospacedSystemFont), Noto Sans JP 400/500/700 ->
// Hiragino Sans W3/W5/W6. Nothing is bundled or downloaded.
#import <AppKit/AppKit.h>

#include <algorithm>

#include "madoverse/app_strip.hpp"

namespace madoverse::theme {

// sRGB 0xRRGGBB.
inline NSColor* rgb(uint32_t hex, CGFloat alpha = 1) {
    return [NSColor colorWithSRGBRed:CGFloat((hex >> 16) & 0xFF) / 255 green:CGFloat((hex >> 8) & 0xFF) / 255 blue:CGFloat(hex & 0xFF) / 255 alpha:alpha];
}

// ---- 3.1 colours -------------------------------------------------------------------------------
inline NSColor* ink() { return rgb(0x141414); }            // text, the main button's ground
inline NSColor* paper() { return rgb(0xF4F4F2); }          // library, import, settings
inline NSColor* paperBlue() { return rgb(0xEEF0F5); }      // home, mode choice, the depth library
inline NSColor* panel(CGFloat alpha = 0.94) { return rgb(0xFAFAF8, alpha); } // floating panels, the strip (0.94), cards (0.97)
inline NSColor* textSecondary() { return rgb(0x3A3A37); }  // body text's notes
inline NSColor* textMuted() { return rgb(0x5E5E5A); }      // monospaced labels
inline NSColor* accent(CGFloat alpha = 1) { return rgb(0x1F2BE0, alpha); } // ultramarine: selection, progress, On, the state dot
inline NSColor* accentLight() { return rgb(0x3B46E6); }
inline NSColor* accentDeep() { return rgb(0x121A8F); }
inline NSColor* night() { return rgb(0x0B0E24); }
inline NSColor* nightDeep() { return rgb(0x0E1030); }
inline NSColor* warmDawn() { return rgb(0xF08A4B); }       // time of day only (chapter 6, idea A)
inline NSColor* warmDusk() { return rgb(0xE8743B); }
inline NSColor* warmPale() { return rgb(0xF3D6C4); }
inline NSColor* problemGround() { return rgb(0xFCE8E6); }  // something missing
inline NSColor* problemText() { return rgb(0x9A2A1C); }
inline NSColor* problemDot() { return rgb(0xC2410C); }
inline NSColor* switchOff() { return rgb(0xB8B8B2); }
inline NSColor* dotOff() { return rgb(0x9A9A94); }         // the tracking dot with tracking off (Main)
inline NSColor* iconOff() { return rgb(0x8A8A85); }        // the tracking button with tracking off (Main)
inline NSColor* hairline() { return rgb(0x141414, 0.08); } // ink 8%
inline NSColor* border() { return rgb(0x141414, 0.20); }   // ink 20%
inline NSColor* divider() { return rgb(0x141414, 0.12); }  // the strip's separators (Main)
inline NSColor* dotIdle() { return rgb(0x141414, 0.18); }  // the strip's other scenes (Main)
inline NSColor* hover() { return rgb(0x141414, 0.06); }    // a round button under the pointer
inline NSColor* inkHover() { return rgb(0x2E2E2E); }       // the ink button under the pointer
// Shadows of floating things are blue: rgba(16, 24, 110, 0.06 .. 0.22).
inline NSColor* shadow() { return rgb(0x10186E); }
constexpr CGFloat kShadowOpacityLow = 0.06, kShadowOpacity = 0.14, kShadowOpacityHigh = 0.22;
// Chromatic aberration: red and blue fringes of the logo and the cards' edges.
inline NSColor* aberrationRed() { return rgb(0xFF2D6F, 0.65); }
inline NSColor* aberrationBlue() { return rgb(0x00B4FF, 0.65); }
// Text over the scene itself (the corner labels): dark over a light scene, light over a dark one
// (Main's scenes 01 and 03).
inline NSColor* sceneInk(bool dark) { return dark ? rgb(0xF2F2F0) : ink(); }
inline NSColor* sceneMuted(bool dark) { return dark ? rgb(0xA9A9B8) : rgb(0x4A4A55); }
// A faint halo of the opposite tone keeps the labels legible over a busy photograph.
inline NSColor* sceneHalo(bool dark) { return dark ? rgb(0x000000, 0.45) : rgb(0xFFFFFF, 0.55); }
constexpr CGFloat kSceneHaloRadius = 4;

// ---- 3.2 type ----------------------------------------------------------------------------------
// Sizes: the logo 30 (home 176), headings 84-112, titles in a screen 20-40, body 13-17, labels
// 11-12 (never below 11).
constexpr CGFloat kLogoSize = 30, kHomeLogoSize = 176, kLabelSize = 11, kStripTitleSize = 15;
// Tracking of the heavy display face, in em: the logo -0.04, headings down to -0.055.
constexpr CGFloat kLogoTrackingEm = -0.04, kHeadingTrackingEm = -0.055;

inline NSFont* display(CGFloat size) { return [NSFont systemFontOfSize:size weight:NSFontWeightHeavy]; }
inline NSFont* mono(CGFloat size, NSFontWeight weight = NSFontWeightRegular) {
    return [NSFont monospacedSystemFontOfSize:std::max(size, kLabelSize) weight:weight];
}
// weight: 400, 500 or 700 as in the design (Noto Sans JP); Hiragino Sans, else the system font.
inline NSFont* body(CGFloat size, int weight = 400) {
    NSString* name = weight >= 700 ? @"HiraginoSans-W6" : weight >= 500 ? @"HiraginoSans-W5" : @"HiraginoSans-W3";
    NSFont* f = [NSFont fontWithName:name size:size];
    return f ? f : [NSFont systemFontOfSize:size weight:weight >= 700 ? NSFontWeightBold : weight >= 500 ? NSFontWeightMedium : NSFontWeightRegular];
}
// Text in the display face with its tracking.
inline NSAttributedString* displayText(NSString* text, CGFloat size, NSColor* colour, CGFloat trackingEm = kLogoTrackingEm) {
    return [[NSAttributedString alloc] initWithString:text ? text : @""
                                           attributes:@{NSFontAttributeName : display(size), NSKernAttributeName : @(trackingEm * size),
                                                        NSForegroundColorAttributeName : colour}];
}

// ---- 3.3 shape and motion ----------------------------------------------------------------------
// Radii: the strip, buttons and filters are pills (999 in the design: half the height), cards 12,
// panels 18-26. Anything pressable is at least 44 pt.
constexpr CGFloat kRadiusCard = 12, kRadiusPanel = 18, kRadiusPanelLarge = 26, kMinTarget = 44;
// The strip goes after 3 s untouched, fading out in 0.5 s; it comes in quickly.
constexpr double kStripIdleS = 3, kStripFadeOutS = 0.5, kStripFadeInS = 0.2;
// Hover: things lift by 6 pt in 0.25 s (cards; not the window's strip).
constexpr CGFloat kHoverLift = 6;
constexpr double kHoverS = 0.25;
// The logo's chromatic aberration (app_strip.hpp): 1 pt at rest, +20 pt per m/s of the eye's
// speed (0.3 m/s, a brisk lean, gives 7), a flash of 8 pt with 0.4 % chance per 30 Hz step that
// decays x0.88 per step, at most 12 pt. The eye's speed comes from /api/v1/status (rebuilt every
// 100 ms), read at 10 Hz while the strip shows.
constexpr madoverse::AberrationParams kAberration{1, 20, 8, 0.004, 0.88, 12};
constexpr double kAberrationStepS = 1.0 / 30, kEyePollS = 0.1;
// The logo's fringes are offset by this share of the amount, each way.
constexpr CGFloat kAberrationOffset = 0.6;

// ---- 4.1 the window and its strip (Main.dc.html, 1512 x 982 pt) --------------------------------
constexpr CGFloat kCornerTop = 36, kCornerSide = 44, kCornerBottom = 40; // the corner labels' insets
constexpr CGFloat kLogoGap = 6;            // between the logo and its line
constexpr CGFloat kCornerDot = 7, kCornerDotGap = 8, kKeysGap = 18, kCornerLineGap = 6;
constexpr CGFloat kCornerMaxWidth = 380;   // a longer line is cut short
constexpr CGFloat kCornerClearance = 16;   // a bottom corner that would come nearer the strip goes above it
constexpr CGFloat kCornerRoom = 12;        // around a corner's labels, for the halo and the logo's fringes
constexpr CGFloat kStripBottom = 32;       // the strip's distance from the bottom
constexpr CGFloat kStripPadding = 6, kStripGap = 4, kStripButton = 44;
constexpr CGFloat kStripIcon = 18, kStripPlayIcon = 16;
constexpr CGFloat kStripCenterPadding = 14, kStripCenterMin = 220, kStripCenterMax = 320, kStripCenterGap = 6;
constexpr CGFloat kStripDot = 6, kStripDotActive = 18, kStripDotHeight = 3, kStripDotGap = 4;
constexpr CGFloat kStripDividerHeight = 24, kStripDividerMargin = 6;
constexpr CGFloat kStripSlider = 96, kStripVolumeValue = 28, kStripVolumeGap = 10;
constexpr CGFloat kStripShadowRadius = 18, kStripShadowY = 6, kStripShadowMargin = 28; // room for the shadow around the pill

} // namespace madoverse::theme
