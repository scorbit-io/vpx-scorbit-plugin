// license:GPLv3+

#include "ProcessArgs.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#elif defined(__APPLE__)
#include <crt_externs.h>
#else
#include <fstream>
#include <iterator>
#endif

namespace Scorbit
{

#if defined(_WIN32)

static std::string Utf8(const wchar_t* s)
{
   const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
   if (n <= 1)
      return { };
   std::string out(static_cast<size_t>(n - 1), '\0');
   WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr);
   return out;
}

std::vector<std::string> ProcessArguments()
{
   // Split as VPX splits its own command line.
   int count = 0;
   LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &count);
   if (argv == nullptr)
      return { };
   std::vector<std::string> args;
   for (int i = 0; i < count; i++)
      args.push_back(Utf8(argv[i]));
   LocalFree(argv);
   return args;
}

#elif defined(__APPLE__)

std::vector<std::string> ProcessArguments()
{
   const int count = *_NSGetArgc();
   char** argv = *_NSGetArgv();
   std::vector<std::string> args;
   for (int i = 0; i < count && argv[i] != nullptr; i++)
      args.emplace_back(argv[i]);
   return args;
}

#else

std::vector<std::string> ProcessArguments()
{
   // NUL-separated, each argument NUL-terminated.
   std::ifstream in("/proc/self/cmdline", std::ios::binary);
   const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
   std::vector<std::string> args;
   for (size_t at = 0; at < all.size();)
   {
      const size_t end = all.find('\0', at);
      args.push_back(all.substr(at, end == std::string::npos ? std::string::npos : end - at));
      if (end == std::string::npos)
         break;
      at = end + 1;
   }
   return args;
}

#endif

}
