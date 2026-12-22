// license:GPLv3+

#pragma once

#include <string>
#include <vector>

namespace Scorbit
{

// The host process's command line, as UTF-8 arguments with the program first; empty if unknown.
// The plugin API does not say which settings file VPX loaded, so its -Ini is read from here. Kept
// out of other sources so windows.h's macros reach nothing else.
std::vector<std::string> ProcessArguments();

}
