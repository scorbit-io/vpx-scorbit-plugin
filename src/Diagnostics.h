// license:GPLv3+

#pragma once

// Diagnostic events (protocol 1.4): what the plugin chose to show the player, and why, queued on
// the API thread and sent by the socket worker when the daemon accepts them.

#include "WireProtocol.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace Scorbit
{

class DiagReporter final
{
public:
   using Clock = std::chrono::steady_clock;

   // Status lines beyond this drop the oldest: no daemon has taken them for a long while.
   static constexpr size_t QUEUE_LIMIT = 32;
   // A status line shown again within this is not reported again.
   static constexpr std::chrono::seconds REPEAT_AFTER { 60 };

   static uint64_t UtcMsNow()
   {
      using namespace std::chrono;
      return static_cast<uint64_t>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
   }

   // Any thread. A state (codes 1 to 3) replaces the last one under its code, and every session
   // that takes diagnostics is told the current ones. A status line (4 and 5) is queued unless it
   // was reported under its code within REPEAT_AFTER. The text is cut to MAX_DIAG_TEXT_BYTES first.
   // True when the state changed or the line was queued.
   bool Report(uint16_t code, const std::string& text, Clock::time_point now, uint64_t utcMs)
   {
      std::string cut = Wire::TruncateUtf8(text, Wire::MAX_DIAG_TEXT_BYTES);
      std::lock_guard<std::mutex> lock(m_mutex);
      if (!IsLine(code))
      {
         auto [it, added] = m_state.try_emplace(code, Wire::DiagEvent { code, utcMs, cut });
         if (!added && it->second.text == cut)
            return false;
         it->second = { code, utcMs, std::move(cut) };
         return true;
      }
      std::erase_if(m_shown, [now](const auto& e) { return now - e.second >= REPEAT_AFTER; });
      if (!m_shown.emplace(std::make_pair(code, cut), now).second)
         return false;
      if (m_lines.size() >= QUEUE_LIMIT)
         m_lines.pop_front();
      m_lines.push_back({ code, utcMs, std::move(cut) });
      return true;
   }

   bool Report(uint16_t code, const std::string& text) { return Report(code, text, Clock::now(), UtcMsNow()); }

   // Any thread, for one session. Appends each state that differs from what sent records, updating
   // it, then every queued line, oldest first. A new session starts with sent empty.
   void Collect(std::map<uint16_t, std::string>& sent, std::deque<Wire::DiagEvent>& out)
   {
      std::lock_guard<std::mutex> lock(m_mutex);
      for (const auto& [code, event] : m_state)
      {
         auto [it, added] = sent.try_emplace(code, event.text);
         if (added || it->second != event.text)
         {
            it->second = event.text;
            out.push_back(event);
         }
      }
      for (Wire::DiagEvent& e : m_lines)
         out.push_back(std::move(e));
      m_lines.clear();
   }

   // Any thread: a session that does not take diagnostics drops the queued lines. States are kept.
   void DropLines()
   {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_lines.clear();
   }

private:
   static bool IsLine(uint16_t code) { return code == Wire::DIAG_STATUS_BANNER || code == Wire::DIAG_STATUS_VPX_NOTICE; }

   std::mutex m_mutex;
   std::map<uint16_t, Wire::DiagEvent> m_state;
   std::deque<Wire::DiagEvent> m_lines;
   std::map<std::pair<uint16_t, std::string>, Clock::time_point> m_shown;
};

// The file name VPX's -Ini option names in the process arguments, or "" when it is not given.
// Matched as VPX does, either '-' or '/' and any case; the last one wins. Never the path.
inline std::string IniOverrideFileName(const std::vector<std::string>& args)
{
   std::string found;
   for (size_t i = 1; i + 1 < args.size(); i++)
   {
      const std::string& a = args[i];
      if (a.size() != 4 || (a[0] != '-' && a[0] != '/'))
         continue;
      std::string name = a.substr(1);
      std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (name == "ini")
         found = Wire::TableFileName(args[i + 1]);
   }
   return found;
}

}
