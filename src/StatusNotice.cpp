// license:GPLv3+

#include "StatusNotice.h"

namespace Scorbit
{

namespace
{

std::string Unknown(uint8_t value)
{
   return "unknown (" + std::to_string(value) + ')';
}

std::string SessionName(uint8_t value)
{
   switch (value)
   {
   case Wire::SESSION_NONE: return "no game";
   case Wire::SESSION_TRACKING: return "tracking";
   case Wire::SESSION_NO_DATA: return "no data";
   case Wire::SESSION_HIDDEN: return "hidden";
   default: return Unknown(value);
   }
}

std::string SystemName(uint8_t value)
{
   switch (value)
   {
   case Wire::SYSTEM_OK: return "ok";
   case Wire::SYSTEM_UNPAIRED: return "not paired";
   case Wire::SYSTEM_OFFLINE: return "offline";
   case Wire::SYSTEM_DEGRADED: return "degraded";
   default: return Unknown(value);
   }
}

bool KnownSession(uint8_t value)
{
   return value == Wire::SESSION_NONE || value == Wire::SESSION_TRACKING || value == Wire::SESSION_NO_DATA
      || value == Wire::SESSION_HIDDEN;
}

bool KnownSystem(uint8_t value)
{
   return value <= Wire::SYSTEM_DEGRADED;
}

// A protocol 1.2 daemon's authentication state, when it alone says something is wrong; the
// light reads it the same way (StatusLight.cpp), so the words match the colours.
const char* AuthProblem(const Wire::Status& status)
{
   if (!status.hasAuthStatus)
      return nullptr;
   switch (status.authStatus)
   {
   case Wire::AUTH_NOT_AUTHENTICATED: return "not authenticated";
   case Wire::AUTH_FAILED: return "authentication failed";
   case Wire::AUTH_UNPAIRED: return status.systemState == Wire::SYSTEM_OK ? "not paired" : nullptr;
   default: return nullptr;
   }
}

}

// ASCII, because the notification font has no symbol glyphs we can rely on (SB-6003).
std::string StatusNotifier::Marker(const Wire::Status& status)
{
   if (!KnownSession(status.sessionState) || !KnownSystem(status.systemState))
      return "[?]";
   if (status.sessionState == Wire::SESSION_NO_DATA || status.systemState != Wire::SYSTEM_OK || AuthProblem(status) != nullptr)
      return "[!]";
   return "[OK]";
}

bool StatusNotifier::NoDataOnly(const Wire::Status& status)
{
   return status.sessionState == Wire::SESSION_NO_DATA && status.systemState == Wire::SYSTEM_OK && AuthProblem(status) == nullptr;
}

StatusNotifier::StatusNotifier(Clock::time_point start)
{
   m_current.since = start;
}

std::string StatusNotifier::Describe(const Wire::Status& status)
{
   // Hidden is never posted, so it carries no marker.
   if (status.sessionState == Wire::SESSION_HIDDEN)
      return "Scorbit: hidden" + (status.supportText.empty() ? std::string() : " - " + status.supportText);
   const char* auth = AuthProblem(status);
   std::string text = Marker(status) + " Scorbit: " + SessionName(status.sessionState) + ", "
      + (auth != nullptr ? std::string(auth) : SystemName(status.systemState));
   if (!status.supportText.empty())
      text += " - " + status.supportText;
   return text;
}

std::string StatusNotifier::DescribeNoSession(const std::string& reason)
{
   return "[!] Scorbit: no data, no connection to the Scorbit VPX Helper" + (reason.empty() ? std::string() : " - " + reason);
}

std::string StatusNotifier::DescribeEarlier(const std::string& described)
{
   const std::string head = "] Scorbit: ";
   const size_t at = described.find(head);
   if (at == std::string::npos)
      return "During the game: " + described;
   return described.substr(0, at) + "] Scorbit, during the game: " + described.substr(at + head.size());
}

void StatusNotifier::NewTable()
{
   m_posted.clear();
   TableEnded();
}

void StatusNotifier::TableEnded()
{
   m_inGame = false;
   m_authoredGame = false;
   m_lostInGame = false;
   m_afterGame = false;
   // The worker ends the old table's game on its next Declare; a frame before that must not.
   m_current.history.romGame = false;
   m_current.history.romGameEndsAt = { };
}

void StatusNotifier::GameStarted(uint32_t warningsNow)
{
   m_authoredGame = true;
   m_authoredGames++;
   m_authoredStartWarnings = warningsNow;
}

void StatusNotifier::GameEnded()
{
   m_authoredGame = false;
}

std::string StatusNotifier::Want(Clock::time_point now) const
{
   // A session still waiting for its first Status, or a loss younger than the grace, keeps
   // what is posted: a quick reconnect into the same state is not a transition.
   if (m_current.inSession)
      return m_current.haveStatus ? Describe(m_current.status) : std::string();
   if (now - m_current.since >= NO_SESSION_AFTER)
      return DescribeNoSession(m_current.reason);
   return { };
}

bool StatusNotifier::RomGameInProgress(Clock::time_point now) const
{
   const StatusHistory& h = m_current.history;
   if (!h.romGame)
      return false;
   if (h.romGameEndsAt != Clock::time_point { } && now >= h.romGameEndsAt)
      return false;
   // The worker drops the game itself on a reconnect this late; this is the same bound while
   // there is still no connection.
   if (!m_current.inSession && now - m_current.since >= ROM_GAME_LOST_AFTER)
      return false;
   return true;
}

NoticeAction StatusNotifier::Frame(std::unique_ptr<StatusRecord> taken, bool showStatus, int notices, bool authored, Clock::time_point now)
{
   if (taken)
      m_current = std::move(*taken);
   const StatusHistory& h = m_current.history;

   // The game, by the table's kind. A ROM game that began (and maybe ended) since the last
   // frame shows as a moved start count; an authored one as a GameStarted call.
   const bool quiet = notices == NOTICES_OUTSIDE_GAME;
   const uint32_t starts = authored ? m_authoredGames : h.romGames;
   if (authored != m_authoredLast)
   {
      m_authoredLast = authored;
      m_seenStarts = starts;
   }
   const bool startedSince = quiet && starts != m_seenStarts;
   m_seenStarts = starts;
   const bool inGame = quiet && (authored ? m_authoredGame : RomGameInProgress(now));
   const bool wasInGame = m_inGame;
   m_inGame = inGame;
   const bool started = !wasInGame && (inGame || startedSince);
   const bool ended = (wasInGame || startedSince) && !inGame;
   if (started)
   {
      // Marked at the start itself, not at a frame: a table-load warning and the tracking, or
      // a warning and the script's game_start, can arrive between two frames.
      m_warningsAtStart = authored ? m_authoredStartWarnings : h.warningsAtGameStart;
      m_lostInGame = false;
      m_afterGame = false;
   }
   m_seenWarnings = h.warnings;

   const bool noDataNow = m_current.inSession && m_current.haveStatus && NoDataOnly(m_current.status);
   if (!noDataNow)
      m_noDataSince = { };
   else if (m_noDataSince == Clock::time_point { })
      m_noDataSince = now;

   const bool hidden = m_current.inSession && m_current.haveStatus && m_current.status.sessionState == Wire::SESSION_HIDDEN;
   if (!showStatus || notices == NOTICES_NEVER || hidden)
   {
      m_posted.clear();
      return { };
   }

   NoticeAction action;
   const std::string want = Want(now);
   if (inGame)
   {
      if (started && !m_posted.empty() && now - m_postedAt < NOTICE_LIFETIME)
         action = { NoticeAction::Kind::Expire, m_posted };
      // The plugin's own [!], which no daemon Status counts: reported at the end if it recovers.
      if (!m_current.inSession && want.starts_with("[!]"))
      {
         m_lostInGame = true;
         m_lostText = want;
      }
      return action;
   }

   if (ended)
   {
      // One notice if anything went wrong during the game: the current state when it is
      // still [!], else the [!] that came up meanwhile. The current state then counts as
      // shown either way, so a change back to [OK] does not follow with a second notice.
      if (want.starts_with("[!]"))
         action = { NoticeAction::Kind::Post, want };
      else if (h.warnings != m_warningsAtStart && !h.lastWarning.empty())
         action = { NoticeAction::Kind::Post, DescribeEarlier(h.lastWarning) };
      else if (m_lostInGame)
         action = { NoticeAction::Kind::Post, DescribeEarlier(m_lostText) };
      // With nothing current to acknowledge, the summary itself is what a game may take down.
      m_posted = want.empty() ? action.text : want;
      // Only a post is on screen to take down: a game starting right after one that ended
      // quietly must not expire a notice that was never there.
      if (action.kind == NoticeAction::Kind::Post)
         m_postedAt = now;
      m_lostInGame = false;
      // A ROM game's end is the daemon's own no game, already current here.
      m_afterGame = authored;
      return action;
   }

   if (want.empty())
      return { };
   // StatusNotices 2 shows changes during a game; a no data blip there waits out the grace.
   if (!quiet && noDataNow && now - m_noDataSince < NO_DATA_GRACE && (authored ? m_authoredGame : RomGameInProgress(now)))
      return { };
   // After a script's game_end the daemon still says tracking until it has taken the batch,
   // then no game: that settling is not news, and must not replace a [!] the end posted.
   // Any [!] is news.
   if (m_afterGame && want.starts_with("[OK]"))
   {
      // One settling change is consumed; what changes after it is news again.
      if (want != m_posted)
      {
         m_posted = want;
         m_afterGame = false;
      }
      return { };
   }
   if (want == m_posted && !(want.starts_with("[!]") && now - m_postedAt >= REFRESH_EVERY))
      return { };
   m_posted = want;
   m_postedAt = now;
   m_afterGame = false;
   return { NoticeAction::Kind::Post, want };
}

const char* const PinMameHint::TEXT = "[!] Scorbit can't track this table: if it is a ROM table, switch on VPX's PinMAME "
                                      "plugin (Settings > Plugins), or let Scorbit Desktop do it";

void PinMameHint::TableStarted(Clock::time_point now)
{
   m_running = true;
   m_startedAt = now;
   m_postedThisTable = false;
   m_posted = false;
}

void PinMameHint::TableEnded()
{
   // Nothing renders after the table, so whatever was posted expires on its own.
   m_running = false;
   m_postedThisTable = false;
   m_posted = false;
}

NoticeAction PinMameHint::Frame(bool pinmameLoaded, bool controller, bool authored, bool showStatus, int notices, Clock::time_point now)
{
   const bool holds = m_running && now - m_startedAt >= GRACE && !pinmameLoaded && !controller && !authored;
   const bool allowed = showStatus && notices != NOTICES_NEVER;
   if (!holds || !allowed)
   {
      if (!m_posted)
         return { };
      m_posted = false;
      // Once VPX has dropped it, a take-down would push the text again for a frame.
      if (now - m_postedAt >= StatusNotifier::NOTICE_LIFETIME)
         return { };
      return { NoticeAction::Kind::Expire, TEXT };
   }
   // Kept across a suppression, so hiding and showing again never posts out of turn.
   if (m_postedThisTable && (notices != NOTICES_ALWAYS || now - m_postedAt < StatusNotifier::REFRESH_EVERY))
      return { };
   m_postedThisTable = true;
   m_posted = true;
   m_postedAt = now;
   return { NoticeAction::Kind::Post, TEXT };
}

}
