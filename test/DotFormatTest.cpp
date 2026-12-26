// license:GPLv3+

// The dot formats an overlay is composited into, as VPX's ControllerPlugin.h lays them out.

#include "DotFormat.h"

#include "Check.h"

#include <array>

using namespace Scorbit;

namespace
{

// One dot, in a buffer that shows a write past the format's size.
std::array<uint8_t, 6> Dot(unsigned int format, float luminance)
{
   std::array<uint8_t, 6> out;
   out.fill(0xEE);
   DotFormat::EncodeWhite(format, luminance, out.data());
   return out;
}

void TestSizes()
{
   CHECK(DotFormat::BytesPerPixel(DotFormat::LUM32F) == 4);
   CHECK(DotFormat::BytesPerPixel(DotFormat::SRGB888) == 3);
   CHECK(DotFormat::BytesPerPixel(DotFormat::SRGB565) == 2);
   CHECK(DotFormat::BytesPerPixel(DotFormat::SBGRA8888) == 4);
   CHECK_MSG(DotFormat::BytesPerPixel(0) == 0 && DotFormat::BytesPerPixel(5) == 0, "an unknown format is skipped");
}

void TestControllerFormats()
{
   CHECK(DotFormat::IsControllerFormat(DotFormat::LUM32F));
   CHECK(DotFormat::IsControllerFormat(DotFormat::SRGB888));
   CHECK_MSG(DotFormat::IsControllerFormat(DotFormat::SBGRA8888), "PinMAME's colour video displays from 10.9 RC3");
   CHECK(!DotFormat::IsControllerFormat(DotFormat::SRGB565));
   CHECK(!DotFormat::IsControllerFormat(5));
}

void TestEncoding()
{
   using Bytes = std::array<uint8_t, 6>;
   CHECK((Dot(DotFormat::SRGB888, 1.f) == Bytes { 255, 255, 255, 0xEE, 0xEE, 0xEE }));
   CHECK((Dot(DotFormat::SRGB565, 1.f) == Bytes { 0xFF, 0xFF, 0xEE, 0xEE, 0xEE, 0xEE }));
   CHECK((Dot(DotFormat::SBGRA8888, 1.f) == Bytes { 255, 255, 255, 255, 0xEE, 0xEE }));
   CHECK_MSG((Dot(DotFormat::SBGRA8888, 0.f) == Bytes { 0, 0, 0, 255, 0xEE, 0xEE }), "black is opaque");
   // Linear 0.5 is sRGB 188.
   CHECK((Dot(DotFormat::SRGB888, 0.5f) == Bytes { 188, 188, 188, 0xEE, 0xEE, 0xEE }));
   CHECK((Dot(DotFormat::SBGRA8888, 0.5f) == Bytes { 188, 188, 188, 255, 0xEE, 0xEE }));

   const std::vector<uint8_t> dark = DotFormat::BlackFrame(DotFormat::SBGRA8888, 2);
   CHECK_MSG((dark == std::vector<uint8_t> { 0, 0, 0, 255, 0, 0, 0, 255 }), "a blank frame is opaque black");
   CHECK((DotFormat::BlackFrame(DotFormat::SRGB565, 3) == std::vector<uint8_t>(6, 0)));

   const Bytes lum = Dot(DotFormat::LUM32F, 0.5f);
   float v = 0.f;
   std::memcpy(&v, lum.data(), sizeof(v));
   CHECK_MSG(v == 0.5f && lum[4] == 0xEE, "LUM32F stays linear");
}

}

int main()
{
   TestSizes();
   TestControllerFormats();
   TestEncoding();
   return ScorbitTest::Summary("dot_format_test");
}
