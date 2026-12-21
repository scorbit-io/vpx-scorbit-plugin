// license:GPLv3+

// Diagnostic events before the wire: which reports are queued, and the -Ini file name.

#include "Diagnostics.h"

#include "Check.h"

#include <chrono>
#include <map>

using namespace Scorbit;

namespace
{

using Clock = DiagReporter::Clock;

std::deque<Wire::DiagEvent> Collected(DiagReporter& r, std::map<uint16_t, std::string>& sent)
{
   std::deque<Wire::DiagEvent> out;
   r.Collect(sent, out);
   return out;
}

void TestStatesAreToldOncePerChangeAndPerSession()
{
   DiagReporter r;
   const Clock::time_point t0 { };
   CHECK(r.Report(Wire::DIAG_STATUS_WINDOW_MODE, "light corner 2", t0, 10));
   CHECK_MSG(!r.Report(Wire::DIAG_STATUS_WINDOW_MODE, "light corner 2", t0 + std::chrono::hours(1), 11), "unchanged, however late");
   CHECK(r.Report(Wire::DIAG_INI_OVERRIDE, "cab.ini", t0, 12));

   std::map<uint16_t, std::string> session;
   std::deque<Wire::DiagEvent> got = Collected(r, session);
   CHECK(got.size() == 2);
   if (got.size() == 2)
   {
      CHECK(got[0] == (Wire::DiagEvent { Wire::DIAG_INI_OVERRIDE, 12, "cab.ini" }));
      CHECK(got[1] == (Wire::DiagEvent { Wire::DIAG_STATUS_WINDOW_MODE, 10, "light corner 2" }));
   }
   CHECK_MSG(Collected(r, session).empty(), "told once per session");

   // A change, and a change back before the session collects: the session already knows it.
   CHECK(r.Report(Wire::DIAG_STATUS_WINDOW_MODE, "light off", t0, 13));
   CHECK(r.Report(Wire::DIAG_STATUS_WINDOW_MODE, "light corner 2", t0, 14));
   CHECK(Collected(r, session).empty());
   CHECK(r.Report(Wire::DIAG_STATUS_WINDOW_MODE, "light off", t0, 15));
   got = Collected(r, session);
   CHECK(got.size() == 1 && got[0].text == "light off" && got[0].utcMs == 15);

   // A new session is told every current state again.
   std::map<uint16_t, std::string> next;
   got = Collected(r, next);
   CHECK(got.size() == 2 && got[1].text == "light off");
   // Dropping lines for an older daemon keeps the states.
   r.DropLines();
   std::map<uint16_t, std::string> third;
   CHECK(Collected(r, third).size() == 2);
}

void TestStatusLinesRepeatAfterAMinute()
{
   DiagReporter r;
   const Clock::time_point t0 { };
   const std::string line = "[!] Scorbit: no data";
   CHECK(r.Report(Wire::DIAG_STATUS_BANNER, line, t0, 1));
   CHECK(!r.Report(Wire::DIAG_STATUS_BANNER, line, t0 + std::chrono::seconds(59), 2));
   // Another line, or the same line shown the other way, is its own report.
   CHECK(r.Report(Wire::DIAG_STATUS_BANNER, "[?] Scorbit: checking", t0 + std::chrono::seconds(1), 3));
   CHECK(r.Report(Wire::DIAG_STATUS_VPX_NOTICE, line, t0 + std::chrono::seconds(1), 4));
   CHECK(r.Report(Wire::DIAG_STATUS_BANNER, line, t0 + std::chrono::seconds(60), 5));
   CHECK(!r.Report(Wire::DIAG_STATUS_BANNER, line, t0 + std::chrono::seconds(61), 6));
   std::map<uint16_t, std::string> session;
   const std::deque<Wire::DiagEvent> got = Collected(r, session);
   CHECK(got.size() == 4 && got.front().utcMs == 1 && got.back().utcMs == 5);
   CHECK_MSG(Collected(r, session).empty(), "lines go once, to one session");
   CHECK(r.Report(Wire::DIAG_STATUS_VPX_NOTICE, "[!] other", t0 + std::chrono::seconds(70), 7));
   r.DropLines();
   CHECK(Collected(r, session).empty());
}

void TestTextIsCutAndTheQueueBounded()
{
   DiagReporter r;
   const Clock::time_point t0 { };
   // 199 ASCII bytes then a two-byte sequence: the sequence would end at 201, so it goes whole.
   CHECK(r.Report(Wire::DIAG_BANNER_UNAVAILABLE, std::string(199, 'a') + "\xc3\xa9" "tail", t0, 1));
   std::map<uint16_t, std::string> session;
   std::deque<Wire::DiagEvent> got = Collected(r, session);
   CHECK(got.size() == 1 && got[0].text == std::string(199, 'a'));
   CHECK_MSG(!Wire::Encode(got[0]).empty(), "a cut text always encodes");

   for (uint64_t i = 0; i < DiagReporter::QUEUE_LIMIT + 5; i++)
      r.Report(Wire::DIAG_STATUS_BANNER, "[!] line " + std::to_string(i), t0, i);
   got = Collected(r, session);
   CHECK(got.size() == DiagReporter::QUEUE_LIMIT);
   CHECK_MSG(!got.empty() && got.front().utcMs == 5 && got.back().utcMs == DiagReporter::QUEUE_LIMIT + 4, "the oldest lines go first");
}

void TestIniOverrideFileName()
{
   CHECK(IniOverrideFileName({ }).empty());
   CHECK(IniOverrideFileName({ "VPinballX_BGFX", "-Play", "t.vpx" }).empty());
   CHECK(IniOverrideFileName({ "VPinballX_BGFX", "-Ini", "/Users/someone/cab.ini", "-Play", "t.vpx" }) == "cab.ini");
   CHECK(IniOverrideFileName({ "VPinballX64.exe", "/ini", "C:\\Users\\someone\\vpx\\cab.ini" }) == "cab.ini");
   CHECK(IniOverrideFileName({ "x", "-INI", "a.ini", "-ini", "b.ini" }) == "b.ini");
   CHECK_MSG(IniOverrideFileName({ "x", "-Ini" }).empty(), "no value");
   CHECK_MSG(IniOverrideFileName({ "-Ini", "a.ini" }).empty(), "the program name is not an option");
   CHECK_MSG(IniOverrideFileName({ "x", "-TableIni", "t.ini" }).empty(), "the table's settings file is another option");
   CHECK(IniOverrideFileName({ "x", "-Ini", "plain.ini" }) == "plain.ini");
}

}

int main()
{
   TestStatesAreToldOncePerChangeAndPerSession();
   TestStatusLinesRepeatAfterAMinute();
   TestTextIsCutAndTheQueueBounded();
   TestIniOverrideFileName();
   return ScorbitTest::Summary("diagnostics_test");
}
