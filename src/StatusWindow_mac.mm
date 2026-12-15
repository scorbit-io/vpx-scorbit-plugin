// license:GPLv3+

#include "StatusWindow.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include <chrono>
#include <cmath>
#include <string>

// A plain NSPanel, never a subclass: VPX unloads this dylib while AppKit can still reach the
// window, and an object whose class lived here then crashes AppKit's window cache at quit.
// A borderless panel already refuses key and main, which keeps the playfield focused.
// Nothing handed to Core Animation is a literal of this dylib either (docs/status-window.md).
namespace Scorbit
{

static constexpr CGFloat SIZE = 44;
static constexpr CGFloat INSET = 16;
static constexpr CGFloat RING_RADIUS = 18.5;
static constexpr CGFloat SEGMENT = 3;
static constexpr CGFloat DOT = 9;
static constexpr CGFloat DOT_OFFSET = 10;
static constexpr double RING_PULSE_S = 1.5;
static constexpr double FLASH_S = 0.5;
static constexpr CGFloat CAPTION_GAP = 8;
static constexpr CGFloat CAPTION_MAX_WIDTH = 360;
static constexpr CGFloat CAPTION_PAD_X = 8;
static constexpr CGFloat CAPTION_PAD_Y = 5;

static NSPanel* panel = nil;
static CALayer* ring = nil;
static NSMutableArray<CALayer*>* segments = nil;
static CALayer* systemDot = nil;
static CALayer* sessionDot = nil;
static CATextLayer* glyph = nil;
static CAShapeLayer* flashRing = nil;
static LightView shown;
static int shownCorner = 0;
static id activeObserver = nil;
static id resignObserver = nil;
// The caption beside the light while the cursor hovers over it (docs/status-notices.md, "Hover").
static NSPanel* captionPanel = nil;
static NSTextField* captionField = nil;
static std::string shownCaption;
static HoverTracker hover;

// A heap copy: Core Animation keeps keys and key paths past the dylib's unload.
static NSString* Heap(const char* s)
{
   return [NSString stringWithUTF8String:s];
}

static CGColorRef Color(LightRgb rgb)
{
   return [NSColor colorWithSRGBRed:rgb.r / 255.0 green:rgb.g / 255.0 blue:rgb.b / 255.0 alpha:1].CGColor;
}

// The playfield's screen. VPX plays only while the playfield holds keyboard focus, and on macOS it
// makes the backglass, score view and topper unfocusable, so while VPX is active its key window
// is the playfield. Before that, the main screen; Place runs again on activation and every tick.
static NSScreen* PlayfieldScreen()
{
   NSWindow* key = [NSApp keyWindow];
   return (key != nil && key != panel && key.screen != nil) ? key.screen : [NSScreen mainScreen];
}

static void Place(int corner)
{
   const NSRect area = PlayfieldScreen().frame;
   const CGFloat x = (corner == 1 || corner == 3) ? NSMinX(area) + INSET : NSMaxX(area) - INSET - SIZE;
   const CGFloat y = (corner == 3 || corner == 4) ? NSMinY(area) + INSET : NSMaxY(area) - INSET - SIZE;
   if (!NSEqualPoints(panel.frame.origin, NSMakePoint(x, y)))
      [panel setFrameOrigin:NSMakePoint(x, y)];
}

static CALayer* Disc(CALayer* parent, CGFloat diameter, CGPoint centre)
{
   CALayer* layer = [CALayer layer];
   layer.bounds = CGRectMake(0, 0, diameter, diameter);
   layer.position = centre;
   layer.cornerRadius = diameter / 2;
   [parent addSublayer:layer];
   return layer;
}

static void Build()
{
   CALayer* root = panel.contentView.layer;
   root.cornerRadius = SIZE / 2;
   // Dark behind the light, so its colours read over a bright playfield.
   root.backgroundColor = [NSColor colorWithSRGBRed:0 green:0 blue:0 alpha:0.6].CGColor;
   const CGPoint c = CGPointMake(SIZE / 2, SIZE / 2);

   ring = [CALayer layer];
   ring.frame = CGRectMake(0, 0, SIZE, SIZE);
   [root addSublayer:ring];
   segments = [NSMutableArray arrayWithCapacity:Light::RING_SEGMENTS];
   for (size_t i = 0; i < Light::RING_SEGMENTS; i++)
   {
      // From the top, clockwise, like the pad's LED 0.
      const double a = M_PI / 2 - 2 * M_PI * static_cast<double>(i) / Light::RING_SEGMENTS;
      [segments addObject:Disc(ring, SEGMENT, CGPointMake(c.x + RING_RADIUS * std::cos(a), c.y + RING_RADIUS * std::sin(a)))];
   }

   flashRing = [CAShapeLayer layer];
   flashRing.frame = CGRectMake(0, 0, SIZE, SIZE);
   CGPathRef circle = CGPathCreateWithEllipseInRect(CGRectMake(c.x - RING_RADIUS, c.y - RING_RADIUS, 2 * RING_RADIUS, 2 * RING_RADIUS), nullptr);
   flashRing.path = circle;
   CGPathRelease(circle);
   flashRing.fillColor = nil;
   flashRing.strokeColor = [NSColor whiteColor].CGColor;
   flashRing.lineWidth = SEGMENT;
   flashRing.opacity = 0;
   [root addSublayer:flashRing];

   systemDot = Disc(root, DOT, CGPointMake(c.x - DOT_OFFSET, c.y));
   sessionDot = Disc(root, DOT, CGPointMake(c.x + DOT_OFFSET, c.y));

   glyph = [CATextLayer layer];
   glyph.bounds = CGRectMake(0, 0, 8, 14);
   glyph.position = c;
   glyph.font = (__bridge CFTypeRef)[NSFont boldSystemFontOfSize:12];
   glyph.fontSize = 12;
   glyph.alignmentMode = kCAAlignmentCenter;
   glyph.foregroundColor = [NSColor whiteColor].CGColor;
   glyph.contentsScale = PlayfieldScreen().backingScaleFactor;
   [root addSublayer:glyph];
}

static void ShowDot(CALayer* layer, const LightDot& dot)
{
   [layer removeAllAnimations];
   layer.hidden = !dot.lit;
   if (!dot.lit)
      return;
   layer.backgroundColor = Color(dot.rgb);
   // The device's blink, run by the window server, so it costs VPX's render path nothing.
   const double period = (dot.onMs + dot.offMs) / 1000.0;
   CAKeyframeAnimation* blink = [CAKeyframeAnimation animationWithKeyPath:Heap("opacity")];
   blink.values = [NSArray arrayWithObjects:[NSNumber numberWithDouble:1], [NSNumber numberWithDouble:0], nil];
   blink.keyTimes = [NSArray arrayWithObjects:[NSNumber numberWithDouble:0], [NSNumber numberWithDouble:dot.onMs / 1000.0 / period],
      [NSNumber numberWithDouble:1], nil];
   blink.calculationMode = kCAAnimationDiscrete;
   blink.duration = period;
   blink.repeatCount = HUGE_VALF;
   [layer addAnimation:blink forKey:Heap("blink")];
}

static void ShowRing(const LightView& view)
{
   [ring removeAllAnimations];
   ring.hidden = view.ring == LightRing::Dark;
   if (ring.hidden)
      return;
   for (size_t i = 0; i < Light::RING_SEGMENTS; i++)
      segments[i].backgroundColor = view.ring == LightRing::Solid ? Color(view.ringRgb)
         : [NSColor colorWithHue:static_cast<double>(i) / Light::RING_SEGMENTS saturation:1 brightness:1 alpha:1].CGColor;
   if (view.ring != LightRing::Rainbow)
      return;
   CABasicAnimation* pulse = [CABasicAnimation animationWithKeyPath:Heap("opacity")];
   pulse.fromValue = [NSNumber numberWithDouble:1];
   pulse.toValue = [NSNumber numberWithDouble:0.35];
   pulse.duration = RING_PULSE_S;
   pulse.autoreverses = YES;
   pulse.repeatCount = HUGE_VALF;
   [ring addAnimation:pulse forKey:Heap("pulse")];
}

static void Show(const LightView& view)
{
   [CATransaction begin];
   [CATransaction setDisableActions:YES];
   ShowDot(systemDot, view.system);
   ShowDot(sessionDot, view.session);
   ShowRing(view);
   glyph.string = view.glyph == LightGlyph::Problem ? Heap("!") : view.glyph == LightGlyph::Unknown ? Heap("?") : Heap("");
   [CATransaction commit];
}

static void Flash()
{
   CAKeyframeAnimation* flash = [CAKeyframeAnimation animationWithKeyPath:Heap("opacity")];
   flash.values = [NSArray arrayWithObjects:[NSNumber numberWithDouble:0], [NSNumber numberWithDouble:1], [NSNumber numberWithDouble:0], nil];
   flash.keyTimes = [NSArray arrayWithObjects:[NSNumber numberWithDouble:0], [NSNumber numberWithDouble:0.3], [NSNumber numberWithDouble:1], nil];
   flash.duration = FLASH_S;
   [flashRing addAnimation:flash forKey:Heap("flash")];
}

// A borderless, non-activating, click-through panel like the light's, holding one of AppKit's own
// labels. Placed beside the light on the side toward the screen's centre, level with it.
static void ShowCaption(const std::string& text)
{
   if (captionPanel == nil)
   {
      captionPanel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 10, 10)
                                                styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
      captionPanel.opaque = NO;
      captionPanel.backgroundColor = [NSColor clearColor];
      captionPanel.hasShadow = NO;
      captionPanel.ignoresMouseEvents = YES;
      captionPanel.hidesOnDeactivate = NO;
      captionPanel.releasedWhenClosed = NO;
      captionPanel.level = NSStatusWindowLevel;
      captionPanel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary
         | NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
      captionPanel.contentView.wantsLayer = YES;
      captionPanel.contentView.layer.cornerRadius = 6;
      captionPanel.contentView.layer.backgroundColor = [NSColor colorWithSRGBRed:0 green:0 blue:0 alpha:0.6].CGColor;
      captionField = [NSTextField labelWithString:Heap("")];
      captionField.font = [NSFont systemFontOfSize:12];
      captionField.textColor = [NSColor whiteColor];
      captionField.lineBreakMode = NSLineBreakByWordWrapping;
      // Wrapped, never cut: the support text may run to its 256-byte limit, and its last line
      // can be the instruction. The panel stays within the screen below.
      captionField.maximumNumberOfLines = 0;
      captionField.preferredMaxLayoutWidth = CAPTION_MAX_WIDTH;
      [captionPanel.contentView addSubview:captionField];
   }
   if (text != shownCaption)
   {
      // The daemon's text is copied off the wire unvalidated; a byte sequence that is not
      // UTF-8 is shown as Latin-1 rather than handed to AppKit as nil.
      NSString* shown = Heap(text.c_str());
      if (shown == nil)
         shown = [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSISOLatin1StringEncoding];
      captionField.stringValue = shown != nil ? shown : Heap("");
      const NSSize size = captionField.fittingSize;
      captionField.frame = NSMakeRect(CAPTION_PAD_X, CAPTION_PAD_Y, size.width, size.height);
      [captionPanel setContentSize:NSMakeSize(size.width + 2 * CAPTION_PAD_X, size.height + 2 * CAPTION_PAD_Y)];
      shownCaption = text;
   }
   const NSRect light = panel.frame;
   const NSRect area = PlayfieldScreen().frame;
   const NSSize size = captionPanel.frame.size;
   const bool lightOnRight = NSMidX(light) > NSMidX(area);
   const CGFloat x = lightOnRight ? NSMinX(light) - CAPTION_GAP - size.width : NSMaxX(light) + CAPTION_GAP;
   const CGFloat y = std::fmin(std::fmax(NSMidY(light) - size.height / 2, NSMinY(area)), NSMaxY(area) - size.height);
   if (!NSEqualPoints(captionPanel.frame.origin, NSMakePoint(x, y)))
      [captionPanel setFrameOrigin:NSMakePoint(x, y)];
   captionPanel.alphaValue = panel.alphaValue;
   if (!captionPanel.visible && [NSApp isActive])
      [captionPanel orderFrontRegardless];
}

static void HideCaption()
{
   if (captionPanel != nil && captionPanel.visible)
      [captionPanel orderOut:nil];
}

static void RemoveAnimations(CALayer* layer)
{
   [layer removeAllAnimations];
   for (CALayer* sub in layer.sublayers)
      RemoveAnimations(sub);
}

static void Hide()
{
   // Released here, not by a later pool drain: the observers' blocks are code in this dylib,
   // which VPX unloads right after.
   @autoreleasepool
   {
      [[NSNotificationCenter defaultCenter] removeObserver:activeObserver];
      [[NSNotificationCenter defaultCenter] removeObserver:resignObserver];
      activeObserver = resignObserver = nil;
      RemoveAnimations(panel.contentView.layer);
      [panel orderOut:nil];
      [panel close];
      panel = nil;
      [captionPanel orderOut:nil];
      [captionPanel close];
      captionPanel = nil;
      captionField = nil;
      shownCaption.clear();
      ring = systemDot = sessionDot = nil;
      segments = nil;
      glyph = nil;
      flashRing = nil;
   }
   // Commit now: the run loop's own commit comes after VPX has unloaded the dylib.
   [CATransaction flush];
}

bool UpdateStatusWindow(int corner, const LightView& view, double opacity, bool flash, const std::string& caption)
{
   if (corner < 1 || corner > 4 || !view.visible)
   {
      if (panel != nil)
         Hide();
      shownCorner = 0;
      return false;
   }
   const bool appeared = panel == nil;
   @autoreleasepool
   {
      if (appeared)
      {
         panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, SIZE, SIZE)
                                            styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                              backing:NSBackingStoreBuffered
                                                defer:NO];
         panel.opaque = NO;
         panel.backgroundColor = [NSColor clearColor];
         panel.hasShadow = NO;
         panel.ignoresMouseEvents = YES;
         // Not hidesOnDeactivate: a panel first ordered front while VPX is still inactive (the
         // game starts before VPX activates) is never brought back by it. Follow activation instead.
         panel.hidesOnDeactivate = NO;
         panel.releasedWhenClosed = NO;
         panel.level = NSStatusWindowLevel;
         // VPX's fullscreen is its own Space; only a full-screen-auxiliary window shows there.
         panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary
            | NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
         panel.contentView.wantsLayer = YES;
         Build();

         // queue:nil delivers on the posting thread, which for these is the main thread.
         NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
         activeObserver = [center addObserverForName:NSApplicationDidBecomeActiveNotification object:nil queue:nil
                                          usingBlock:^(NSNotification*) { Place(shownCorner); [panel orderFrontRegardless]; }];
         resignObserver = [center addObserverForName:NSApplicationDidResignActiveNotification object:nil queue:nil
                                          usingBlock:^(NSNotification*) { [panel orderOut:nil]; [captionPanel orderOut:nil]; }];
      }
      if (appeared || !(view == shown))
      {
         Show(view);
         shown = view;
      }
      if (flash)
         Flash();
      panel.alphaValue = opacity;
   }
   shownCorner = corner;
   Place(corner);
   if (appeared && [NSApp isActive])
      [panel orderFrontRegardless];
   // Hover: the cursor's global position, read with no input of our own, so the light stays
   // click-through. The caption shows while the cursor has moved lately and is over the light.
   @autoreleasepool
   {
      const NSPoint mouse = [NSEvent mouseLocation];
      const bool over = NSPointInRect(mouse, panel.frame);
      if (hover.Tick(mouse.x, mouse.y, over, false, std::chrono::steady_clock::now()) && !caption.empty())
         ShowCaption(caption);
      else
         HideCaption();
   }
   return appeared;
}

// --- The status alert banner (docs/status-banner.md) ---------------------------------------
// A third panel of the same kind, centred at the bottom of the playfield window or above VPX's
// notices (StatusBannerPosition), turned with the playfield, shown only while an alert is up.
// Released, and its last transaction flushed, at unload.

static NSPanel* bannerPanel = nil;
static NSView* bannerBox = nil;  // the box, drawn upright and turned in the panel with the playfield
static NSTextField* bannerField = nil;
static CAShapeLayer* bannerShape = nil;
static CATextLayer* bannerGlyph = nil;
static BannerText bannerShown;
static BannerPosition bannerPosition = BannerPosition::Bottom;
static BannerView bannerView;
static NSRect bannerArea = NSZeroRect;
static bool bannerUp = false;
static std::chrono::steady_clock::time_point bannerUntil { };

static NSColor* BannerColour(uint32_t rgb, CGFloat alpha = 1)
{
   return [NSColor colorWithSRGBRed:(rgb >> 16 & 0xFF) / 255.0 green:(rgb >> 8 & 0xFF) / 255.0 blue:(rgb & 0xFF) / 255.0 alpha:alpha];
}

static void BuildBanner()
{
   bannerPanel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 10, 10)
                                            styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                              backing:NSBackingStoreBuffered
                                                defer:NO];
   bannerPanel.opaque = NO;
   bannerPanel.backgroundColor = [NSColor clearColor];
   bannerPanel.hasShadow = NO;
   bannerPanel.ignoresMouseEvents = YES;
   bannerPanel.hidesOnDeactivate = NO;
   bannerPanel.releasedWhenClosed = NO;
   bannerPanel.level = NSStatusWindowLevel;
   bannerPanel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary
      | NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
   bannerBox = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 10, 10)];
   bannerBox.wantsLayer = YES;
   [bannerPanel.contentView addSubview:bannerBox];
   CALayer* root = bannerBox.layer;
   root.backgroundColor = BannerColour(0x000000, BANNER_BOX_OPACITY).CGColor;
   bannerShape = [CAShapeLayer layer];
   [root addSublayer:bannerShape];
   bannerGlyph = [CATextLayer layer];
   bannerGlyph.alignmentMode = kCAAlignmentCenter;
   bannerGlyph.foregroundColor = [NSColor blackColor].CGColor;
   [root addSublayer:bannerGlyph];
   bannerField = [NSTextField labelWithString:Heap("")];
   bannerField.textColor = BannerColour(BANNER_TEXT_RGB);
   bannerField.lineBreakMode = NSLineBreakByWordWrapping;
   bannerField.maximumNumberOfLines = BANNER_MAX_LINES;
   bannerField.cell.truncatesLastVisibleLine = YES;
   [bannerBox addSubview:bannerField];
}

// The playfield window's frame, where the banner sits: VPX's key window while it is active (see
// PlayfieldScreen), else the main screen's. In fullscreen the two are the same.
static NSRect PlayfieldArea()
{
   NSWindow* key = [NSApp keyWindow];
   return (key != nil && key != panel && key != bannerPanel && key.screen != nil) ? key.frame : [NSScreen mainScreen].frame;
}

// Sizes and places the banner for its text within this area, in points (docs/status-banner.md, "Size"),
// turned with the playfield.
static void LayoutBanner(const BannerText& banner, BannerPosition position, const BannerView& view, NSRect area, NSScreen* screen)
{
   const int turns = BannerQuarterTurns(view, NSWidth(area), NSHeight(area));
   double playfieldWidth = 0, playfieldHeight = 0;
   BannerPlayfieldSize(turns, NSWidth(area), NSHeight(area), playfieldWidth, playfieldHeight);
   const CGFloat height = BANNER_TEXT_HEIGHT;
   NSFont* font = [NSFont boldSystemFontOfSize:height];
   const CGFloat pad = std::ceil(height / 2);
   const CGFloat icon = std::ceil(font.ascender - font.descender);
   const CGFloat maxText = std::floor(BannerMaxWidth(turns, playfieldWidth)) - 3 * pad - icon;

   // The daemon's text is copied off the wire unvalidated, as for the caption.
   NSString* text = Heap(banner.text.c_str());
   if (text == nil)
      text = [[NSString alloc] initWithBytes:banner.text.data() length:banner.text.size() encoding:NSISOLatin1StringEncoding];
   bannerField.font = font;
   bannerField.stringValue = text != nil ? text : Heap("");
   bannerField.preferredMaxLayoutWidth = maxText;
   NSSize fit = bannerField.fittingSize;
   fit.width = std::fmin(std::ceil(fit.width), maxText);
   fit.height = std::ceil(fit.height);

   const CGFloat width = pad + icon + pad + fit.width + pad;
   const CGFloat inner = std::fmax(fit.height, icon);
   const CGFloat boxHeight = pad + inner + pad;
   bannerField.frame = NSMakeRect(pad + icon + pad, pad + (inner - fit.height) / 2, fit.width, fit.height);
   // Placed y down from the area's top; AppKit counts y up. NSView turns anticlockwise.
   const BannerRect at = PlaceBanner(position, turns, NSWidth(area), NSHeight(area), width, boxHeight, 1);
   [bannerPanel setContentSize:NSMakeSize(at.w, at.h)];
   [bannerPanel setFrameOrigin:NSMakePoint(std::round(NSMinX(area) + at.x), std::round(NSMaxY(area) - at.y - at.h))];
   bannerBox.frameCenterRotation = 0;
   bannerBox.frame = NSMakeRect((at.w - width) / 2, (at.h - boxHeight) / 2, width, boxHeight);
   bannerBox.frameCenterRotation = -90.0 * turns;

   // The icon sits level with the first line: a yellow triangle for a problem, else a white disc.
   [CATransaction begin];
   [CATransaction setDisableActions:YES];
   CALayer* root = bannerBox.layer;
   root.cornerRadius = pad / 2;
   const CGRect box = CGRectMake(pad, boxHeight - pad - icon, icon, icon);
   CGMutablePathRef path = CGPathCreateMutable();
   const bool problem = banner.icon == BannerIcon::Problem;
   if (problem)
   {
      CGPathMoveToPoint(path, nullptr, CGRectGetMidX(box), CGRectGetMaxY(box));
      CGPathAddLineToPoint(path, nullptr, CGRectGetMaxX(box), CGRectGetMinY(box));
      CGPathAddLineToPoint(path, nullptr, CGRectGetMinX(box), CGRectGetMinY(box));
      CGPathCloseSubpath(path);
   }
   else
      CGPathAddEllipseInRect(path, nullptr, box);
   bannerShape.path = path;
   CGPathRelease(path);
   bannerShape.fillColor = BannerColour(problem ? BANNER_PROBLEM_RGB : BANNER_ICON_RGB).CGColor;
   const CGFloat glyphSize = std::round(icon * (problem ? 0.55 : 0.65));
   bannerGlyph.font = (__bridge CFTypeRef)[NSFont boldSystemFontOfSize:glyphSize];
   bannerGlyph.fontSize = glyphSize;
   bannerGlyph.string = problem ? Heap("!") : banner.icon == BannerIcon::Unknown ? Heap("?") : Heap("i");
   // A triangle's middle sits low; its glyph follows it.
   const CGFloat glyphHeight = std::ceil(glyphSize * 1.2);
   const CGFloat centreY = problem ? CGRectGetMinY(box) + icon * 0.36 : CGRectGetMidY(box);
   bannerGlyph.frame = CGRectMake(CGRectGetMinX(box), centreY - glyphHeight / 2, icon, glyphHeight);
   bannerGlyph.contentsScale = screen.backingScaleFactor;
   [CATransaction commit];
}

bool StatusBannerSupported()
{
   // Built here, so a banner that can't be made never drops a state VPX's notice would show.
   @autoreleasepool
   {
      if (bannerPanel == nil)
         BuildBanner();
      return bannerPanel != nil;
   }
}

bool ShowStatusBanner(const BannerText& banner, BannerPosition position, const BannerView& view, double lifetimeSeconds)
{
   @autoreleasepool
   {
      if (bannerPanel == nil)
         BuildBanner();
      // No panel, no banner: the caller posts VPX's notice instead.
      if (bannerPanel == nil)
         return false;
      const NSRect area = PlayfieldArea();
      if (!(banner == bannerShown) || position != bannerPosition || !(view == bannerView) || !NSEqualRects(area, bannerArea))
      {
         LayoutBanner(banner, position, view, area, PlayfieldScreen());
         bannerShown = banner;
         bannerPosition = position;
         bannerView = view;
         bannerArea = area;
      }
      bannerUp = true;
      bannerUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int64_t>(lifetimeSeconds * 1000));
      if ([NSApp isActive] && !bannerPanel.visible)
         [bannerPanel orderFrontRegardless];
   }
   return true;
}

void HideStatusBanner()
{
   bannerUp = false;
   if (bannerPanel != nil && bannerPanel.visible)
      [bannerPanel orderOut:nil];
}

// A laid-out panel can't fail mid-display, so nothing is ever handed to VPX's notice here.
bool TickStatusBanner(bool release)
{
   if (release)
   {
      bannerUp = false;
      if (bannerPanel == nil)
         return false;
      @autoreleasepool
      {
         [bannerPanel orderOut:nil];
         [bannerPanel close];
         bannerPanel = nil;
         bannerBox = nil;
         bannerField = nil;
         bannerShape = nil;
         bannerGlyph = nil;
         bannerShown = { };
         bannerArea = NSZeroRect;
      }
      // Commit now: the run loop's own commit comes after VPX has unloaded the dylib.
      [CATransaction flush];
      return false;
   }
   if (bannerUp && std::chrono::steady_clock::now() >= bannerUntil)
      bannerUp = false;
   if (bannerPanel == nil)
      return false;
   // Up only while VPX is in front; back on return if the alert is still current.
   const bool want = bannerUp && [NSApp isActive];
   if (want)
   {
      // Follows the playfield window: moved, resized, made fullscreen, or first seen on this return.
      @autoreleasepool
      {
         const NSRect area = PlayfieldArea();
         if (!NSEqualRects(area, bannerArea))
         {
            LayoutBanner(bannerShown, bannerPosition, bannerView, area, PlayfieldScreen());
            bannerArea = area;
         }
      }
   }
   if (want && !bannerPanel.visible)
      [bannerPanel orderFrontRegardless];
   else if (!want && bannerPanel.visible)
      [bannerPanel orderOut:nil];
   return false;
}

}
