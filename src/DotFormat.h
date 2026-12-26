// license:GPLv3+

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace Scorbit
{

// The render frame formats an override composites into: VPX's CTLPI_DISPLAY_FORMAT_xxx values.
// Named here because the headers we pin predate SBGRA8888 (VPX 10.9 RC2).
namespace DotFormat
{
inline constexpr unsigned int LUM32F = 1;
inline constexpr unsigned int SRGB888 = 2;
inline constexpr unsigned int SRGB565 = 3;
inline constexpr unsigned int SBGRA8888 = 4; // bytes b,g,r,a; alpha always 255

// 0 for a format we can't composite into.
inline size_t BytesPerPixel(unsigned int format)
{
   switch (format)
   {
   case LUM32F: return sizeof(float);
   case SRGB888: return 3;
   case SRGB565: return 2;
   case SBGRA8888: return 4;
   default: return 0;
   }
}

inline const char* Name(unsigned int format)
{
   switch (format)
   {
   case LUM32F: return "lum32f";
   case SRGB888: return "srgb888";
   case SRGB565: return "srgb565";
   case SBGRA8888: return "sbgra8888";
   default: return "?";
   }
}

// What a controller's own display may publish for us to override it.
inline bool IsControllerFormat(unsigned int format) { return format == LUM32F || format == SRGB888 || format == SBGRA8888; }

// LUM32F is linear; an sRGB output needs it encoded.
inline float LinearToSrgb(float v)
{
   return v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.f / 2.4f) - 0.055f;
}

// White at a linear luminance, as one dot of `format`. Writes BytesPerPixel(format) bytes.
inline void EncodeWhite(unsigned int format, float luminance, uint8_t* out)
{
   const float s = std::clamp(LinearToSrgb(luminance), 0.f, 1.f);
   const uint8_t s8 = static_cast<uint8_t>(s * 255.f + 0.5f);
   switch (format)
   {
   case LUM32F: std::memcpy(out, &luminance, sizeof(float)); break;
   case SRGB888: out[0] = out[1] = out[2] = s8; break;
   case SRGB565:
   {
      const uint16_t r = static_cast<uint16_t>(s * 31.f + 0.5f), g = static_cast<uint16_t>(s * 63.f + 0.5f);
      const uint16_t packed = static_cast<uint16_t>((r << 11) | (g << 5) | r);
      std::memcpy(out, &packed, sizeof(packed));
      break;
   }
   case SBGRA8888:
      out[0] = out[1] = out[2] = s8;
      out[3] = 255;
      break;
   default: break;
   }
}

inline std::vector<uint8_t> BlackFrame(unsigned int format, size_t dots)
{
   const size_t size = BytesPerPixel(format);
   std::vector<uint8_t> frame(dots * size);
   for (size_t i = 0; i < dots; i++)
      EncodeWhite(format, 0.f, frame.data() + i * size);
   return frame;
}
}

}
