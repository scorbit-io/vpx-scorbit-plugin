// license:GPLv3+

#pragma once

// The status alert banner's content and size (docs/status-banner.md), the same on every platform.

#include <algorithm>
#include <chrono>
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

inline constexpr double BANNER_MAX_WIDTH = 0.6;  // of the playfield window's width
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
