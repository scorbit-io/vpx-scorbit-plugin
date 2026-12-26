// license:GPLv3+

#pragma once

// The status alert banner's content and size (docs/status-banner.md), the same on every platform.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace Scorbit
{

enum class BannerIcon
{
   Info,     // [OK]
   Problem,  // [!]
   Unknown,  // [?]
};

struct BannerText
{
   BannerIcon icon = BannerIcon::Info;
   std::string text;

   bool operator==(const BannerText&) const = default;
};

// A notice's leading marker becomes the icon, and the rest is the text. A notice without one
// is shown as information, whole.
inline BannerText BannerFor(const std::string& notice)
{
   static constexpr struct { std::string_view marker; BannerIcon icon; } MARKERS[] = {
      { "[!]", BannerIcon::Problem }, { "[OK]", BannerIcon::Info }, { "[?]", BannerIcon::Unknown } };
   for (const auto& m : MARKERS)
      if (notice.starts_with(m.marker))
      {
         const size_t start = notice.find_first_not_of(' ', m.marker.size());
         return { m.icon, start == std::string::npos ? std::string() : notice.substr(start) };
      }
   return { BannerIcon::Info, notice };
}

// The text's character height in device-independent units (macOS points, or pixels at 96 DPI):
// about VPX's own 13. 20 read as too loud during play (SB-7681).
inline constexpr double BANNER_TEXT_HEIGHT = 14;

inline constexpr double BANNER_MAX_WIDTH = 0.6;         // of the playfield's own width
inline constexpr double BANNER_MAX_WIDTH_TURNED = 0.9;  // the same, with the playfield turned a quarter
inline constexpr int BANNER_MAX_LINES = 2;       // a longer text is cut with an ellipsis

// The look (docs/status-banner.md, "Look"): a dark box the playfield shows through, light grey
// text, yellow only for the problem icon.
inline constexpr double BANNER_BOX_OPACITY = 0.65;
inline constexpr uint32_t BANNER_TEXT_RGB = 0xE6E6E6;
inline constexpr uint32_t BANNER_PROBLEM_RGB = 0xFFD400;
inline constexpr uint32_t BANNER_ICON_RGB = 0xFFFFFF;  // the information and unknown discs

// How long the banner stays up. VPX's notice keeps StatusNotifier::NOTICE_LIFETIME.
inline constexpr std::chrono::milliseconds BANNER_LIFETIME { 3000 };

// [Plugin.Scorbit] StatusBannerPosition.
enum class BannerPosition
{
   Bottom = 0,  // the default
   Top = 1,     // above VPX's notices, the place before SB-7681
};

inline BannerPosition BannerPositionFor(int setting)
{
   return setting == 1 ? BannerPosition::Top : BannerPosition::Bottom;
}

inline constexpr double VPX_NOTICE_TOP = 0.25;   // VPX stacks its notices down from here, of the playfield window's height
inline constexpr double BANNER_GAP = 10;         // DIPs between a top banner's bottom and VPX's first notice
inline constexpr double BANNER_BOTTOM_GAP = 24;  // DIPs between a bottom banner's bottom and the window's

// The banner's top, down from the playfield window's top, in device pixels; scale is device pixels
// per DIP. Its bottom edge is fixed, so a taller banner grows upward. At the top it ends a gap above
// VPX's notices and never covers one (SB-7337). Never above the window's top.
inline double BannerTopOffset(BannerPosition position, double areaHeight, double bannerHeight, double scale)
{
   const double bottom = position == BannerPosition::Top ? VPX_NOTICE_TOP * areaHeight - BANNER_GAP * scale
                                                         : areaHeight - BANNER_BOTTOM_GAP * scale;
   return std::max(0.0, bottom - bannerHeight);
}

// The playfield's view, from VPX's GetActiveViewSetup: its layout mode and its viewport rotation.
struct BannerView
{
   int mode = 0;          // VPX's ViewLayoutMode: 0 legacy, 1 camera, 2 window
   float rotation = 0.f;  // degrees
   bool applied = false;  // rotation is the one on screen, window mode's turn included (VPX 10.9 RC1)

   bool operator==(const BannerView&) const = default;
};

// Quarter turns, clockwise on screen, VPX draws the playfield with in an area of this size: as
// ViewSetup::GetRotation, window mode turning a landscape area by 270 first, and any other angle
// rounded to the nearest quarter. The banner turns with it, so it sits at the playfield's own
// bottom and reads the right way up on a cabinet (SB-7681).
inline int BannerQuarterTurns(const BannerView& view, double areaWidth, double areaHeight)
{
   if (view.mode == 2 && !view.applied)
   {
      const int rotation = static_cast<int>(view.rotation) % 360;
      return ((areaWidth < areaHeight ? 0 : 3) + (rotation < 0 ? rotation + 360 : rotation) / 90) % 4;
   }
   const double turns = std::round(view.rotation / 90.0);
   const int q = static_cast<int>(std::fmod(turns, 4.0));
   return q < 0 ? q + 4 : q;
}

struct BannerRect
{
   double x = 0, y = 0, w = 0, h = 0;

   bool operator==(const BannerRect&) const = default;
};

// The playfield's own width and height on screen: swapped when it is turned a quarter.
inline void BannerPlayfieldSize(int quarterTurns, double areaWidth, double areaHeight, double& width, double& height)
{
   const bool sideways = quarterTurns % 2 != 0;
   width = sideways ? areaHeight : areaWidth;
   height = sideways ? areaWidth : areaHeight;
}

// The widest the banner may be, in the units of playfieldWidth. Turned a quarter, the playfield's
// width is the window's short side, and 60% of it cut the PinMAME hint short (SB-7681).
inline double BannerMaxWidth(int quarterTurns, double playfieldWidth)
{
   return (quarterTurns % 2 != 0 ? BANNER_MAX_WIDTH_TURNED : BANNER_MAX_WIDTH) * playfieldWidth;
}

// Where the banner goes, in device pixels from the area's top left with y down: laid out in the
// playfield's own frame, centred and placed by BannerTopOffset, then turned with the playfield. A
// banner of bannerWidth by bannerHeight comes out bannerHeight by bannerWidth when turned a quarter.
inline BannerRect PlaceBanner(BannerPosition position, int quarterTurns, double areaWidth, double areaHeight,
   double bannerWidth, double bannerHeight, double scale)
{
   double fw = 0, fh = 0;
   BannerPlayfieldSize(quarterTurns, areaWidth, areaHeight, fw, fh);
   const double u = (fw - bannerWidth) / 2;  // in the playfield's frame
   const double v = BannerTopOffset(position, fh, bannerHeight, scale);
   switch (quarterTurns)
   {
   case 1:  // the playfield's bottom is the area's left
      return { fh - v - bannerHeight, u, bannerHeight, bannerWidth };
   case 2:  // its bottom is the area's top
      return { fw - u - bannerWidth, fh - v - bannerHeight, bannerWidth, bannerHeight };
   case 3:  // its bottom is the area's right
      return { v, fw - u - bannerWidth, bannerHeight, bannerWidth };
   default:
      return { u, v, bannerWidth, bannerHeight };
   }
}

// The pixel of a banner image of width w and height h, drawn upright, that lands at (x, y) once the
// image is turned quarterTurns clockwise: how each platform without a rotating view turns its bitmap.
inline void BannerSourcePixel(int quarterTurns, int w, int h, int x, int y, int& u, int& v)
{
   switch (quarterTurns)
   {
   case 1: u = y; v = h - 1 - x; break;
   case 2: u = w - 1 - x; v = h - 1 - y; break;
   case 3: u = w - 1 - y; v = x; break;
   default: u = x; v = y; break;
   }
}

// What is left of an alert shown at shownAt, in milliseconds rounded up, or 0 once it is over: how
// long VPX's notice shows an alert the banner lost mid-display.
inline int BannerRemainingMs(std::chrono::steady_clock::time_point shownAt, std::chrono::steady_clock::time_point now,
   std::chrono::milliseconds lifetime)
{
   const auto left = shownAt + lifetime - now;
   return left > std::chrono::steady_clock::duration::zero()
      ? static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(left).count()) : 0;
}

}
