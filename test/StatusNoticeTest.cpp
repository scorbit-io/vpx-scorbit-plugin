// license:GPLv3+

// The Status latch and the transition-only notifier: what the API thread posts,
// frame by frame, for a given run of session states.

#include "StatusBanner.h"
#include "StatusNotice.h"

#include "Check.h"

#include <chrono>
#include <memory>
#include <string>

using namespace Scorbit;
using Clock = StatusNotifier::Clock;
using std::chrono::milliseconds;
using std::chrono::seconds;

namespace
{

const std::string NO_SESSION = "[!] Scorbit: no data, no connection to the Scorbit VPX Helper";

std::unique_ptr<StatusRecord> InSession(uint8_t session, uint8_t system, const std::string& text = "")
{
   auto r = std::make_unique<StatusRecord>();
   r->inSession = true;
   r->haveStatus = true;
   r->status = { session, system, text };
   return r;
}

std::unique_ptr<StatusRecord> Lost(Clock::time_point since, const std::string& reason = "")
{
   auto r = std::make_unique<StatusRecord>();
   r->since = since;
   r->reason = reason;
   return r;
}

// StatusNotices = 2, the behaviour before docs/status-notices.md: the posted text, or empty.
std::string Today(StatusNotifier& n, std::unique_ptr<StatusRecord> taken, bool show, Clock::time_point now)
{
   const NoticeAction a = n.Frame(std::move(taken), show, NOTICES_ALWAYS, false, now);
   return a.kind == NoticeAction::Kind::Post ? a.text : std::string();
}

// StatusNotices = 1, the default.
NoticeAction Quiet(StatusNotifier& n, std::unique_ptr<StatusRecord> taken, Clock::time_point now, bool authored = false)
{
   return n.Frame(std::move(taken), true, NOTICES_OUTSIDE_GAME, authored, now);
}

const NoticeAction NONE { };
NoticeAction Post(const std::string& text) { return { NoticeAction::Kind::Post, text }; }
NoticeAction Expire(const std::string& text) { return { NoticeAction::Kind::Expire, text }; }

// A record as the worker posts it for a ROM table: the Status plus what it remembers.
std::unique_ptr<StatusRecord> Rom(uint8_t session, uint8_t system, const std::string& text, StatusHistory history)
{
   auto r = InSession(session, system, text);
   r->history = std::move(history);
   return r;
}

StatusHistory InGame(uint32_t games = 1) { StatusHistory h; h.romGame = true; h.romGames = games; return h; }
StatusHistory Over(uint32_t games = 1) { StatusHistory h; h.romGames = games; return h; }
StatusHistory Warned(StatusHistory h, uint32_t warnings, const std::string& last) { h.warnings = warnings; h.lastWarning = last; return h; }

const std::string NO_GAME_OK = "[OK] Scorbit: no game, ok";

void TestLatchKeepsOnlyTheLatest()
{
   StatusLatch latch;
   CHECK(latch.Take() == nullptr);
   StatusRecord a, b;
   a.reason = "a";
   b.reason = "b";
   latch.Post(a);
   latch.Post(b);
   const std::unique_ptr<StatusRecord> taken = latch.Take();
   CHECK(taken != nullptr && taken->reason == "b");
   CHECK(latch.Take() == nullptr);
   latch.Post(a); // left in the slot; the destructor frees it
}

void TestNoSessionNoticeAfterFiveSeconds()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Today(n, nullptr, true, t0 + milliseconds(4999)).empty());
   CHECK(Today(n, nullptr, true, t0 + seconds(5)) == NO_SESSION);
   CHECK_MSG(Today(n, nullptr, true, t0 + seconds(6)).empty(), "posted once, not on a timer");
}

void TestRefusalReasonIsTheSupportText()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Today(n, Lost(t0, "busy: another VPX is connected"), true, t0 + seconds(5))
      == NO_SESSION + " - busy: another VPX is connected");
}

void TestTransitionsOnly()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   auto up = std::make_unique<StatusRecord>();
   up->inSession = true;
   CHECK_MSG(Today(n, std::move(up), true, t0 + seconds(10)).empty(), "nothing until the daemon's first Status");
   CHECK(Today(n, InSession(Wire::SESSION_TRACKING, Wire::SYSTEM_OK), true, t0 + seconds(10)) == "[OK] Scorbit: tracking, ok");
   CHECK(Today(n, nullptr, true, t0 + seconds(11)).empty());
   CHECK_MSG(Today(n, InSession(Wire::SESSION_TRACKING, Wire::SYSTEM_OK), true, t0 + seconds(12)).empty(),
      "the same state again is not a transition");
   CHECK(Today(n, InSession(Wire::SESSION_NO_DATA, Wire::SYSTEM_DEGRADED, "no map for this ROM"), true, t0 + seconds(13))
      == "[!] Scorbit: no data, degraded - no map for this ROM");
}

void TestQuickReconnectIsNotATransition()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(!Today(n, InSession(Wire::SESSION_NONE, Wire::SYSTEM_OK), true, t0).empty());
   const Clock::time_point lost = t0 + seconds(30);
   CHECK(Today(n, Lost(lost), true, lost + seconds(2)).empty());
   auto up = std::make_unique<StatusRecord>();
   up->inSession = true;
   CHECK(Today(n, std::move(up), true, lost + seconds(3)).empty());
   CHECK(Today(n, InSession(Wire::SESSION_NONE, Wire::SYSTEM_OK), true, lost + seconds(3)).empty());
}

void TestLossIsCountedFromTheLoss()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(!Today(n, InSession(Wire::SESSION_TRACKING, Wire::SYSTEM_OK), true, t0).empty());
   const Clock::time_point lost = t0 + seconds(60);
   CHECK(Today(n, Lost(lost), true, lost + milliseconds(4900)).empty());
   CHECK(Today(n, nullptr, true, lost + seconds(5)) == NO_SESSION);
}

void TestHiddenPostsNothingAndRepostsAfter()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(!Today(n, InSession(Wire::SESSION_TRACKING, Wire::SYSTEM_OK), true, t0).empty());
   CHECK(Today(n, InSession(Wire::SESSION_HIDDEN, Wire::SYSTEM_OFFLINE), true, t0).empty());
   CHECK_MSG(Today(n, InSession(Wire::SESSION_TRACKING, Wire::SYSTEM_OK), true, t0) == "[OK] Scorbit: tracking, ok",
      "the state after hidden posts, even though it matches the one before");
}

void TestShowStatusOffPostsNothing()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Today(n, nullptr, false, t0 + seconds(5)).empty());
   CHECK(Today(n, InSession(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK), false, t0 + seconds(6)).empty());
   CHECK_MSG(Today(n, nullptr, true, t0 + seconds(7)) == "[!] Scorbit: no data, ok", "turned on, the current state posts");
}

void TestNewTableShowsTheCurrentStateOnce()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(!Today(n, InSession(Wire::SESSION_NONE, Wire::SYSTEM_OK), true, t0).empty());
   n.NewTable();
   CHECK(Today(n, nullptr, true, t0 + seconds(1)) == "[OK] Scorbit: no game, ok");
   CHECK(Today(n, nullptr, true, t0 + seconds(2)).empty());
}

void TestDescribe()
{
   CHECK(StatusNotifier::Describe({ Wire::SESSION_NONE, Wire::SYSTEM_UNPAIRED, "" }) == "[!] Scorbit: no game, not paired");
   CHECK(StatusNotifier::Describe({ 9, 7, "" }) == "[?] Scorbit: unknown (9), unknown (7)");
   CHECK(StatusNotifier::Describe({ Wire::SESSION_HIDDEN, Wire::SYSTEM_OFFLINE, "" }) == "Scorbit: hidden");

   // A protocol 1.2 daemon's authentication state, when it alone is the problem, as the light shows it.
   Wire::Status auth { Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "" };
   auth.hasAuthStatus = true;
   auth.authStatus = Wire::AUTH_FAILED;
   CHECK(StatusNotifier::Describe(auth) == "[!] Scorbit: tracking, authentication failed");
   CHECK(StatusNotifier::Marker(auth) == "[!]");
   auth.authStatus = Wire::AUTH_NOT_AUTHENTICATED;
   CHECK(StatusNotifier::Describe(auth) == "[!] Scorbit: tracking, not authenticated");
   auth.authStatus = Wire::AUTH_UNPAIRED;
   CHECK(StatusNotifier::Describe(auth) == "[!] Scorbit: tracking, not paired");
   auth.systemState = Wire::SYSTEM_OFFLINE;
   CHECK_MSG(StatusNotifier::Describe(auth) == "[!] Scorbit: tracking, offline", "the system state, when it says something itself");
   auth.systemState = Wire::SYSTEM_OK;
   auth.authStatus = Wire::AUTH_PAIRED;
   CHECK(StatusNotifier::Describe(auth) == "[OK] Scorbit: tracking, ok");
}

// Working and not working differ in shape, not only in words.
void TestMarker()
{
   CHECK(StatusNotifier::Marker({ Wire::SESSION_NONE, Wire::SYSTEM_OK, "" }) == "[OK]");
   CHECK(StatusNotifier::Marker({ Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "" }) == "[OK]");
   CHECK(StatusNotifier::Marker({ Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "" }) == "[!]");
   CHECK(StatusNotifier::Marker({ Wire::SESSION_TRACKING, Wire::SYSTEM_UNPAIRED, "" }) == "[!]");
   CHECK(StatusNotifier::Marker({ Wire::SESSION_TRACKING, Wire::SYSTEM_OFFLINE, "" }) == "[!]");
   CHECK(StatusNotifier::Marker({ Wire::SESSION_NONE, Wire::SYSTEM_DEGRADED, "" }) == "[!]");
   CHECK(StatusNotifier::Marker({ 3, Wire::SYSTEM_OK, "" }) == "[?]");
   CHECK(StatusNotifier::Marker({ Wire::SESSION_TRACKING, 4, "" }) == "[?]");
}

// A [!] state that holds is posted again on the interval, and
// nothing else is. The API thread reuses its handle, so it stays one notification.
void TestWarningRefreshesOnTheInterval()
{
   const Clock::time_point t0 = Clock::now();
   const auto every = StatusNotifier::REFRESH_EVERY;
   StatusNotifier n(t0);
   CHECK(Today(n, nullptr, true, t0 + seconds(5)) == NO_SESSION);
   CHECK(Today(n, nullptr, true, t0 + seconds(5) + every - milliseconds(1)).empty());
   CHECK(Today(n, nullptr, true, t0 + seconds(5) + every) == NO_SESSION);
   CHECK_MSG(Today(n, nullptr, true, t0 + seconds(5) + every + seconds(1)).empty(), "timed from the last post");
   CHECK(Today(n, nullptr, true, t0 + seconds(5) + 2 * every) == NO_SESSION);

   const Clock::time_point t1 = t0 + seconds(1000);
   const std::string noData = "[!] Scorbit: no data, ok";
   CHECK(Today(n, InSession(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK), true, t1) == noData);
   CHECK(Today(n, InSession(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK), true, t1 + every - seconds(1)).empty());
   CHECK(Today(n, InSession(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK), true, t1 + every) == noData);
}

// StatusNotices 2 shows changes during a game, but a no data there waits out the grace (SB-7450),
// timed by the worker's run (SB-7454). Outside a game it shows at once
// (TestWarningRefreshesOnTheInterval), and so does any other [!].
StatusHistory NoDataRun(StatusHistory h, Clock::time_point countsAt, const std::string& text = "[!] Scorbit: no data, ok")
{
   h.noDataCountsAt = countsAt;
   h.noDataText = text;
   return h;
}

void TestNoDataGraceInGame()
{
   const Clock::time_point t0 = Clock::now();
   const auto grace = StatusNotifier::NO_DATA_GRACE;
   StatusNotifier n(t0);
   CHECK(Today(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), true, t0) == "[OK] Scorbit: tracking, ok");
   CHECK_MSG(Today(n, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "", NoDataRun(InGame(), t0 + seconds(1) + grace)), true, t0 + seconds(1)).empty(),
      "a blip starts");
   CHECK_MSG(Today(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), true, t0 + seconds(2)).empty(),
      "and ends inside the grace: nothing to report, as the [OK] it left was the last post");

   const Clock::time_point t1 = t0 + seconds(10);
   const std::string noData = "[!] Scorbit: no data, ok";
   CHECK(Today(n, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "", NoDataRun(InGame(), t1 + grace)), true, t1).empty());
   CHECK(Today(n, nullptr, true, t1 + grace - milliseconds(1)).empty());
   CHECK_MSG(Today(n, nullptr, true, t1 + grace) == noData, "a no data that lasts is shown");

   // A recovery the latch overwrote between frames: the second run's own clock, not the first's.
   StatusNotifier o(t0);
   CHECK(Today(o, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), true, t0) == "[OK] Scorbit: tracking, ok");
   CHECK(Today(o, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "", NoDataRun(InGame(), t0 + grace)), true, t0).empty());
   CHECK_MSG(Today(o, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "", NoDataRun(InGame(), t0 + seconds(14) + grace)), true,
                t0 + seconds(15)).empty(), "two short runs a frame apart are not one long one");

   CHECK(StatusNotifier::NoDataOnly({ Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "" }));
   CHECK(!StatusNotifier::NoDataOnly({ Wire::SESSION_NO_DATA, Wire::SYSTEM_OFFLINE, "" }));
   CHECK(!StatusNotifier::NoDataOnly({ Wire::SESSION_NONE, Wire::SYSTEM_DEGRADED, "" }));
   StatusNotifier m(t0);
   CHECK_MSG(Today(m, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OFFLINE, "", InGame()), true, t0) == "[!] Scorbit: no data, offline",
      "no grace for a [!] with another cause");
}

// A run counts from when it passed the grace, not from the next Status (SB-7454): a game the
// script starts after that takes it as before the game, and one it ends after that reports it.
void TestNoDataRunCountsByTime()
{
   const Clock::time_point t0 = Clock::now();
   const auto grace = StatusNotifier::NO_DATA_GRACE;
   const std::string held = "[!] Scorbit: no data, ok - hold";
   StatusHistory h = NoDataRun({ }, t0 + grace, held);
   CHECK(h.WarningsAt(t0 + grace - milliseconds(1)) == 0 && h.WarningsAt(t0 + grace) == 1 && h.LastWarningAt(t0 + grace) == held);
   h.noDataCounted = true;
   CHECK_MSG(h.WarningsAt(t0 + grace) == 0, "a Status that counted it holds it in warnings instead");

   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "hold", NoDataRun({ }, t0 + grace, held)), t0, true) == Post(held));
   const Clock::time_point start = t0 + grace + seconds(5);
   n.GameStarted(NoDataRun({ }, t0 + grace, held).WarningsAt(start));
   CHECK_MSG(Quiet(n, nullptr, start, true) == NONE, "the hold's notice is long gone");
   // The worker ends the run at the next Status and counts it then: before the game, as the baseline already has it.
   CHECK(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", Warned({ }, 1, held)), start + seconds(1), true) == NONE);
   n.GameEnded();
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Warned({ }, 1, held)), start + seconds(60), true) == NONE,
      "a clean game after a pre-game hold reports nothing");

   StatusNotifier m(t0);
   CHECK(Quiet(m, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", { }), t0, true) == Post("[OK] Scorbit: tracking, ok"));
   m.GameStarted(0);
   CHECK(Quiet(m, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "hold", NoDataRun({ }, t0 + seconds(1) + grace, held)), t0 + seconds(1), true)
      == Expire("[OK] Scorbit: tracking, ok"));
   m.GameEnded();
   CHECK_MSG(Quiet(m, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", NoDataRun({ }, t0 + seconds(1) + grace, held)), t0 + seconds(30), true)
         == Post(StatusNotifier::DescribeEarlier(held)), "a run past the grace with no Status since is reported at the game's end");
}

void TestOnlyWarningsRefresh()
{
   const Clock::time_point t0 = Clock::now();
   const auto every = StatusNotifier::REFRESH_EVERY;
   StatusNotifier n(t0);
   CHECK(Today(n, InSession(Wire::SESSION_TRACKING, Wire::SYSTEM_OK), true, t0) == "[OK] Scorbit: tracking, ok");
   CHECK_MSG(Today(n, nullptr, true, t0 + 3 * every).empty(), "[OK] posts once");
   CHECK(Today(n, InSession(Wire::SESSION_TRACKING, 99), true, t0 + 3 * every) == "[?] Scorbit: tracking, unknown (99)");
   CHECK_MSG(Today(n, nullptr, true, t0 + 6 * every).empty(), "[?] posts once");
   CHECK(Today(n, InSession(Wire::SESSION_HIDDEN, Wire::SYSTEM_OFFLINE), true, t0 + 6 * every).empty());
   CHECK_MSG(Today(n, nullptr, true, t0 + 9 * every).empty(), "hidden never posts");
}

// --- StatusNotices = 1: nothing over the playfield while a game is in progress -------------

void TestRomGameIsQuiet()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0) == Post(NO_GAME_OK));
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), t0 + seconds(2)) == Expire(NO_GAME_OK),
      "a notice still on screen is taken down when the game starts");
   const std::string offline = "[!] Scorbit: tracking, offline - API unreachable";
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OFFLINE, "API unreachable", Warned(InGame(), 1, offline)), t0 + seconds(10)) == NONE,
      "a change mid-game is not posted");
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(80)) == NONE, "and not repeated");
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Warned(Over(), 1, offline)), t0 + seconds(100))
      == Post("[!] Scorbit, during the game: tracking, offline - API unreachable"), "at the end, the [!] that came up meanwhile");
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(101)) == NONE, "the current state counts as shown; no second notice");
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_UNPAIRED, "", Warned(Over(), 2, "x")), t0 + seconds(102))
      == Post("[!] Scorbit: no game, not paired"), "outside a game, a change posts as before");
}

void TestEndOfGameCurrentWarning()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0) == Post(NO_GAME_OK));
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), t0 + seconds(6)) == NONE,
      "a notice older than its lifetime is not taken down");
   const std::string ended = "[!] Scorbit: no game, offline - x";
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OFFLINE, "x", Warned(Over(), 1, ended)), t0 + seconds(60)) == Post(ended));
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(60) + StatusNotifier::REFRESH_EVERY) == Post(ended), "and repeats outside a game");
}

void TestNoWarningNoEndNotice()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0) == Post(NO_GAME_OK));
   CHECK(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), t0 + seconds(10)) == NONE);
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Over()), t0 + seconds(60)) == NONE);
   CHECK(Quiet(n, nullptr, t0 + seconds(61)) == NONE);
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "free play", Over()), t0 + seconds(61)) == Post("[OK] Scorbit: no game, ok - free play"),
      "a ROM game has no settling: an [OK] change after it posts");
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame(2)), t0 + seconds(62)) == Expire("[OK] Scorbit: no game, ok - free play"),
      "the fresh post is what the next game takes down");
   StatusNotifier m(t0);
   CHECK(Quiet(m, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0) == Post(NO_GAME_OK));
   CHECK(Quiet(m, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), t0 + seconds(10)) == NONE);
   CHECK(Quiet(m, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Over()), t0 + seconds(60)) == NONE);
   CHECK_MSG(Quiet(m, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame(2)), t0 + seconds(61)) == NONE,
      "a game right after one that ended quietly has nothing to take down (seen live: a spurious take-down)");
}

void TestNoDataNeverStartsAGame()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   const std::string waiting = "[!] Scorbit: no data, ok - waiting for this table's first scores";
   CHECK(Quiet(n, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "waiting for this table's first scores", Warned({ }, 1, waiting)), t0) == Post(waiting));
   CHECK_MSG(Quiet(n, nullptr, t0 + StatusNotifier::REFRESH_EVERY) == Post(waiting), "outside a game, so it repeats");
   CHECK(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", Warned(InGame(), 1, waiting)), t0 + seconds(70)) == NONE);
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "", Warned(InGame(), 2, "[!] Scorbit: no data, ok")), t0 + seconds(80)) == NONE,
      "no data continues the game");
}

void TestNoGameDeferredAfterReconnect()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0) == Post(NO_GAME_OK));
   CHECK(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), t0 + seconds(10)) == NONE);
   StatusHistory deferred = InGame();
   deferred.romGameEndsAt = t0 + seconds(40);
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", deferred), t0 + seconds(35)) == NONE, "still in the game");
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OFFLINE, "x", Warned(deferred, 1, "[!] Scorbit: no game, offline - x")), t0 + seconds(36)) == NONE,
      "a change while deferred is still in the game");
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(40)) == Post("[!] Scorbit: no game, offline - x"), "the game ends when the deferral is up");
}

void TestRomGameLostBound()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), t0) == NONE);
   auto lost = Lost(t0 + seconds(30));
   lost->history = InGame();
   CHECK(Quiet(n, std::move(lost), t0 + seconds(31)) == NONE);
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(36)) == NONE, "no connection is not posted mid-game");
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(30) + StatusNotifier::ROM_GAME_LOST_AFTER) == Post(NO_SESSION),
      "after the bound the game is over and the no-connection state posts");
}

void TestAuthoredGameFollowsTheScript()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0, true) == Post(NO_GAME_OK));
   n.GameStarted(0);
   CHECK(Quiet(n, nullptr, t0 + seconds(1), true) == Expire(NO_GAME_OK));
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Over(3)), t0 + seconds(5), true) == NONE,
      "the daemon's session state plays no part");
   auto lost = Lost(t0 + seconds(10));
   lost->history = Over(3);
   CHECK(Quiet(n, std::move(lost), t0 + seconds(11), true) == NONE);
   CHECK(Quiet(n, nullptr, t0 + seconds(16), true) == NONE);
   n.GameEnded();
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(17), true) == Post(NO_SESSION), "the end-of-game notice carries the no-connection state");

   // An earlier [!] that an [OK] overtook before any frame saw it.
   StatusNotifier m(t0);
   CHECK(Quiet(m, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0, true) == Post(NO_GAME_OK));
   m.GameStarted(0);
   CHECK(Quiet(m, nullptr, t0 + seconds(10), true) == NONE);
   m.GameEnded();
   const std::string notRecorded = "[!] Scorbit: no data, ok - this game was not recorded";
   CHECK(Quiet(m, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Warned({ }, 1, notRecorded)), t0 + seconds(20), true)
      == Post("[!] Scorbit, during the game: no data, ok - this game was not recorded"));
}

void TestGameBetweenFrames()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0) == Post(NO_GAME_OK));
   const std::string offline = "[!] Scorbit: tracking, offline - x";
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Warned(Over(), 1, offline)), t0 + seconds(30))
      == Post("[!] Scorbit, during the game: tracking, offline - x"), "a game that began and ended between frames still gets its notice");
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Over(2)), t0 + seconds(60)) == NONE, "one with nothing wrong gets none");
   // A table-load warning and the tracking that followed it arrived between two frames.
   StatusHistory loadWarned = Warned(Over(3), 2, "[!] Scorbit: no data, ok - waiting for this table's first scores");
   loadWarned.warningsAtGameStart = 2;
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", loadWarned), t0 + seconds(90)) == NONE,
      "a warning from before the game is not reported as during it");
}

void TestLostDuringGameIsReported()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0) == Post(NO_GAME_OK));
   CHECK(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), t0 + seconds(10)) == NONE);
   auto lost = Lost(t0 + seconds(30));
   lost->history = InGame();
   CHECK(Quiet(n, std::move(lost), t0 + seconds(31)) == NONE);
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(40)) == NONE, "past the grace, still quiet in the game");
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), t0 + seconds(50)) == NONE, "reconnected within the bound");
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Over()), t0 + seconds(60))
      == Post("[!] Scorbit, during the game: no data, no connection to the Scorbit VPX Helper"), "the outage is reported at the end");
}

void TestAuthoredEndSettles()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0, true) == Post(NO_GAME_OK));
   n.GameStarted(0);
   CHECK(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), t0 + seconds(10), true) == NONE);
   n.GameEnded();
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(30), true) == NONE, "a clean game ends with no notice");
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Over()), t0 + seconds(31), true) == NONE,
      "the daemon's own game end, arriving after the script's, is not news");
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "free play", Over()), t0 + seconds(32), true)
      == Post("[OK] Scorbit: no game, ok - free play"), "once settled, an [OK] change outside a game posts again");
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_UNPAIRED, "", Warned(Over(), 1, "x")), t0 + seconds(32), true)
      == Post("[!] Scorbit: no game, not paired"), "a [!] after it is");
   // An end that posted a [!]: the daemon's settling [OK] must not replace it.
   StatusNotifier w(t0);
   CHECK(Quiet(w, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0, true) == Post(NO_GAME_OK));
   w.GameStarted(0);
   const std::string held = "[!] Scorbit: no data, ok - can't reach Scorbit to switch tables, retrying";
   CHECK(Quiet(w, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "can't reach Scorbit to switch tables, retrying", Warned(InGame(), 1, held)), t0 + seconds(10), true) == NONE);
   w.GameEnded();
   CHECK(Quiet(w, nullptr, t0 + seconds(30), true) == Post(held));
   CHECK_MSG(Quiet(w, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Warned(Over(), 1, held)), t0 + seconds(31), true) == NONE,
      "the settling [OK] does not replace the end's [!]");
   // A warning that arrived between the last frame and the script's game_start is before the game.
   StatusNotifier b(t0);
   CHECK(Quiet(b, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0, true) == Post(NO_GAME_OK));
   b.GameStarted(1);
   const std::string waiting = "[!] Scorbit: no data, ok - waiting for this table's first scores";
   CHECK(Quiet(b, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", Warned(InGame(), 1, waiting)), t0 + seconds(10), true) == NONE);
   b.GameEnded();
   CHECK_MSG(Quiet(b, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Warned(Over(), 1, waiting)), t0 + seconds(30), true) == NONE,
      "counted at game_start from the latest record, it is not reported as during the game");
   // The daemon's "not recorded" after a held authored game posts as a transition.
   StatusNotifier m(t0);
   CHECK(Quiet(m, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0, true) == Post(NO_GAME_OK));
   m.GameStarted(0);
   m.GameEnded();
   CHECK(Quiet(m, nullptr, t0 + seconds(10), true) == NONE);
   const std::string notRecorded = "[!] Scorbit: no data, ok - this game was not recorded";
   CHECK(Quiet(m, Rom(Wire::SESSION_NO_DATA, Wire::SYSTEM_OK, "this game was not recorded", Warned({ }, 1, notRecorded)), t0 + seconds(11), true)
      == Post(notRecorded));
}

void TestEndSummaryCanBeTakenDown()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", { }), t0, true) == Post(NO_GAME_OK));
   n.GameStarted(0);
   const std::string offline = "[!] Scorbit: tracking, offline - x";
   CHECK(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OFFLINE, "x", Warned(InGame(), 1, offline)), t0 + seconds(10), true) == NONE);
   auto lost = Lost(t0 + seconds(20));
   lost->history = Warned(InGame(), 1, offline);
   CHECK(Quiet(n, std::move(lost), t0 + seconds(21), true) == NONE);
   n.GameEnded();
   const std::string summary = "[!] Scorbit, during the game: tracking, offline - x";
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(22), true) == Post(summary), "ended inside the grace: the summary posts with nothing current");
   n.GameStarted(0);
   CHECK_MSG(Quiet(n, nullptr, t0 + seconds(23), true) == Expire(summary), "and the next game can take it down");
}

void TestSettings()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier never(t0);
   CHECK(never.Frame(Rom(Wire::SESSION_NONE, Wire::SYSTEM_UNPAIRED, "", { }), true, NOTICES_NEVER, false, t0) == NONE);
   CHECK(never.Frame(nullptr, true, NOTICES_NEVER, false, t0 + seconds(5)) == NONE);
   CHECK_MSG(never.Frame(nullptr, true, NOTICES_OUTSIDE_GAME, false, t0 + seconds(6)) == Post("[!] Scorbit: no game, not paired"),
      "turned on, the current state posts");

   StatusNotifier always(t0);
   CHECK(Today(always, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), true, t0) == "[OK] Scorbit: tracking, ok");
   CHECK_MSG(Today(always, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OFFLINE, "x", Warned(InGame(), 1, "y")), true, t0 + seconds(1))
      == "[!] Scorbit: tracking, offline - x", "always: a change mid-game posts");
}

void TestTableEndedClearsTheGame()
{
   const Clock::time_point t0 = Clock::now();
   StatusNotifier n(t0);
   CHECK(Quiet(n, Rom(Wire::SESSION_TRACKING, Wire::SYSTEM_OK, "", InGame()), t0) == NONE);
   n.TableEnded();
   n.NewTable();
   CHECK_MSG(Quiet(n, Rom(Wire::SESSION_NONE, Wire::SYSTEM_OK, "", Over()), t0 + seconds(30)) == Post(NO_GAME_OK),
      "the next table shows its state once, with no end-of-game notice");
}

void TestDescribeEarlier()
{
   CHECK(StatusNotifier::DescribeEarlier("[!] Scorbit: no data, ok - x") == "[!] Scorbit, during the game: no data, ok - x");
   CHECK(StatusNotifier::DescribeEarlier(NO_SESSION) == "[!] Scorbit, during the game: no data, no connection to the Scorbit VPX Helper");
}

// SB-6862: a table with no controller and no declaration while PinMAME is off.
void TestPinMameHint()
{
   using Kind = NoticeAction::Kind;
   const Clock::time_point t0 = Clock::now();
   const auto at = [t0](int ms) { return t0 + milliseconds(ms); };

   // Not before the table starts, and not within the grace.
   PinMameHint h;
   CHECK(h.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(0)).kind == Kind::None);
   h.TableStarted(at(0));
   CHECK(h.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(4999)).kind == Kind::None);
   CHECK(!h.Active(at(0)));

   // Posted once at the grace; by default never again for the table (an original may be in play).
   NoticeAction a = h.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(5000));
   CHECK(a.kind == Kind::Post && a.text == PinMameHint::TEXT && h.Active(at(5000)));
   // Only while VPX shows it, so the daemon's notices are not held back for the whole table.
   CHECK(h.Active(at(9999)) && !h.Active(at(10000)));
   CHECK(h.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(30000)).kind == Kind::None);
   CHECK(h.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(65000)).kind == Kind::None);

   // A controller appearing while VPX still shows it takes it down once, and nothing follows.
   PinMameHint shown;
   shown.TableStarted(at(0));
   CHECK(shown.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(5000)).kind == Kind::Post);
   CHECK(shown.Frame(false, true, false, true, NOTICES_OUTSIDE_GAME, at(6000)).kind == Kind::Expire);
   CHECK(!shown.Active(at(6000)));
   CHECK(shown.Frame(false, true, false, true, NOTICES_OUTSIDE_GAME, at(200000)).kind == Kind::None);

   // After VPX dropped it, no take-down: it would push the text again for a frame.
   CHECK(h.Frame(false, true, false, true, NOTICES_OUTSIDE_GAME, at(66000)).kind == Kind::None);
   CHECK(!h.Active(at(66000)));

   // NOTICES_ALWAYS repeats it every REFRESH_EVERY while it holds.
   PinMameHint always;
   always.TableStarted(at(0));
   CHECK(always.Frame(false, false, false, true, NOTICES_ALWAYS, at(5000)).kind == Kind::Post);
   CHECK(always.Frame(false, false, false, true, NOTICES_ALWAYS, at(64999)).kind == Kind::None);
   CHECK(always.Frame(false, false, false, true, NOTICES_ALWAYS, at(65000)).kind == Kind::Post);

   // PinMAME loaded: never, even with no controller (a table still starting, or an original one).
   PinMameHint loaded;
   loaded.TableStarted(at(0));
   CHECK(loaded.Frame(true, false, false, true, NOTICES_OUTSIDE_GAME, at(60000)).kind == Kind::None);

   // An original table that declares through the SDK: never, even late in the grace.
   PinMameHint declared;
   declared.TableStarted(at(0));
   CHECK(declared.Frame(false, false, true, true, NOTICES_OUTSIDE_GAME, at(4000)).kind == Kind::None);
   CHECK(declared.Frame(false, false, true, true, NOTICES_OUTSIDE_GAME, at(60000)).kind == Kind::None);

   // A declaration after the post takes it down.
   PinMameHint late;
   late.TableStarted(at(0));
   CHECK(late.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(6000)).kind == Kind::Post);
   CHECK(late.Frame(false, false, true, true, NOTICES_OUTSIDE_GAME, at(7000)).kind == Kind::Expire);

   // Settings: ShowStatus 0 or StatusNotices 0 keep it off, and switching one off takes it down.
   for (const int notices : { NOTICES_OUTSIDE_GAME, NOTICES_ALWAYS })
   {
      PinMameHint s;
      s.TableStarted(at(0));
      CHECK(s.Frame(false, false, false, true, notices, at(6000)).kind == Kind::Post);
      CHECK(s.Frame(false, false, false, false, notices, at(7000)).kind == Kind::Expire);
   }
   PinMameHint toNever;
   toNever.TableStarted(at(0));
   CHECK(toNever.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(6000)).kind == Kind::Post);
   CHECK(toNever.Frame(false, false, false, true, NOTICES_NEVER, at(7000)).kind == Kind::Expire);
   // Suppressed and shown again: still once per table, and the 60 s spacing still counts.
   PinMameHint hidden;
   hidden.TableStarted(at(0));
   CHECK(hidden.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(5000)).kind == Kind::Post);
   CHECK(hidden.Frame(false, false, false, false, NOTICES_OUTSIDE_GAME, at(11000)).kind == Kind::None);
   CHECK(hidden.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(12000)).kind == Kind::None);
   CHECK(hidden.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(120000)).kind == Kind::None);
   PinMameHint hiddenAlways;
   hiddenAlways.TableStarted(at(0));
   CHECK(hiddenAlways.Frame(false, false, false, true, NOTICES_ALWAYS, at(5000)).kind == Kind::Post);
   CHECK(hiddenAlways.Frame(false, false, false, false, NOTICES_ALWAYS, at(11000)).kind == Kind::None);
   CHECK(hiddenAlways.Frame(false, false, false, true, NOTICES_ALWAYS, at(12000)).kind == Kind::None);
   CHECK(hiddenAlways.Frame(false, false, false, true, NOTICES_ALWAYS, at(65000)).kind == Kind::Post);
   PinMameHint never;
   never.TableStarted(at(0));
   CHECK(never.Frame(false, false, false, true, NOTICES_NEVER, at(6000)).kind == Kind::None);
   // ShowStatus 0, or the daemon's hidden, from the start: never posted.
   PinMameHint off;
   off.TableStarted(at(0));
   CHECK(off.Frame(false, false, false, false, NOTICES_OUTSIDE_GAME, at(6000)).kind == Kind::None);
   CHECK(!off.Active(at(6000)));

   // The table's end forgets it; the next table waits out its own grace.
   PinMameHint next;
   next.TableStarted(at(0));
   CHECK(next.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(6000)).kind == Kind::Post);
   next.TableEnded();
   CHECK(!next.Active(at(6000)));
   CHECK(next.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(7000)).kind == Kind::None);
   next.TableStarted(at(10000));
   CHECK(next.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(14000)).kind == Kind::None);
   CHECK(next.Frame(false, false, false, true, NOTICES_OUTSIDE_GAME, at(15000)).kind == Kind::Post);
}


// The banner (docs/status-banner.md): the marker becomes the icon.
void TestBanner()
{
   CHECK((BannerFor("[!] Scorbit: no data, offline") == BannerText { BannerIcon::Problem, "Scorbit: no data, offline" }));
   CHECK((BannerFor("[OK] Scorbit: tracking, ok") == BannerText { BannerIcon::Info, "Scorbit: tracking, ok" }));
   CHECK((BannerFor("[?] Scorbit: state 9") == BannerText { BannerIcon::Unknown, "Scorbit: state 9" }));
   CHECK((BannerFor(PinMameHint::TEXT).icon == BannerIcon::Problem));
   CHECK((BannerFor(StatusNotifier::DescribeNoSession("")).icon == BannerIcon::Problem));
   CHECK_MSG((BannerFor("no marker") == BannerText { BannerIcon::Info, "no marker" }), "shown whole, as information");
   CHECK((BannerFor("[!]") == BannerText { BannerIcon::Problem, "" }));
   CHECK_MSG((BannerFor("[!x] odd").icon == BannerIcon::Info), "only the three markers count");

   CHECK(BANNER_TEXT_HEIGHT == 14);  // about VPX's 13
   CHECK(BANNER_MAX_LINES == 2);
   CHECK(BANNER_BOX_OPACITY == 0.65);
   CHECK(BANNER_TEXT_RGB == 0xE6E6E6);
   CHECK(BANNER_PROBLEM_RGB == 0xFFD400);
   CHECK_MSG(BANNER_LIFETIME < StatusNotifier::NOTICE_LIFETIME, "the banner is up 3 s, VPX's notice keeps 5 s");

   // What the banner lost mid-display hands VPX's notice: the rest of the banner's 3 s, not 5 s.
   const auto shown = std::chrono::steady_clock::now();
   const std::chrono::milliseconds life = BANNER_LIFETIME;
   CHECK(BannerRemainingMs(shown, shown, life) == 3000);
   CHECK(BannerRemainingMs(shown, shown + std::chrono::milliseconds(1200), life) == 1800);
   CHECK_MSG(BannerRemainingMs(shown, shown + std::chrono::microseconds(2999001), life) == 1, "rounded up, never 0 while up");
   CHECK(BannerRemainingMs(shown, shown + life, life) == 0);
   CHECK_MSG(BannerRemainingMs(shown, shown + std::chrono::seconds(4), life) == 0, "over before VPX's 5 s would be");

   CHECK(BannerPositionFor(0) == BannerPosition::Bottom);
   CHECK(BannerPositionFor(1) == BannerPosition::Top);
   CHECK_MSG(BannerPositionFor(7) == BannerPosition::Bottom, "out of range is the default");
}

// Bottom (the default): the banner's bottom edge sits BANNER_BOTTOM_GAP above the window's, whatever
// its height, so a taller banner grows upward.
void TestBannerSitsAtTheBottom()
{
   CHECK(BANNER_BOTTOM_GAP == 24);
   // 1080-high window, 1x.
   for (const double h : { 21.0, 40.0 })  // one and two lines
      CHECK_MSG(BannerTopOffset(BannerPosition::Bottom, 1080, h, 1) + h == 1080 - 24, "bottom 24 DIPs above the window's");
   // 2160-high window at 2x: the gap scales.
   CHECK(BannerTopOffset(BannerPosition::Bottom, 2160, 80, 2) == 2160 - 48 - 80);
   CHECK_MSG(BannerTopOffset(BannerPosition::Bottom, 1080, 40, 1) > VPX_NOTICE_TOP * 1080, "below VPX's notices");
   CHECK_MSG(BannerTopOffset(BannerPosition::Bottom, 50, 40, 1) == 0, "never above the window: clamped to its top");
   CHECK(BannerTopOffset(BannerPosition::Bottom, 0, 40, 1) == 0);
}

// Top: VPX's notices stack down from a quarter of the playfield window; the banner ends a gap above
// that line whatever its height, so it never covers one.
void TestBannerTopSitsAboveVpxNotices()
{
   CHECK(VPX_NOTICE_TOP == 0.25);
   // 1080-high window, 1x: line at 270, gap 10.
   for (const double h : { 21.0, 40.0 })
   {
      const double top = BannerTopOffset(BannerPosition::Top, 1080, h, 1);
      CHECK_MSG(top + h == 260, "bottom a gap above the line");
      CHECK(top + h < VPX_NOTICE_TOP * 1080);
   }
   // 2160-high window at 2x: gap and banner scale, the line moves with the window.
   CHECK(BannerTopOffset(BannerPosition::Top, 2160, 80, 2) == 540 - 20 - 80);
   CHECK_MSG(BannerTopOffset(BannerPosition::Top, 200, 82, 1) == 0, "never above the window: clamped to its top");
   CHECK(BannerTopOffset(BannerPosition::Top, 0, 82, 1) == 0);
}

// VPX turns the playfield in a cabinet view; the banner turns with it (SB-7681).
void TestBannerTurnsWithTheView()
{
   // Camera and legacy modes: the rotation, to the nearest quarter, either sign.
   CHECK(BannerQuarterTurns({ 1, 0.f }, 1920, 1080) == 0);
   CHECK(BannerQuarterTurns({ 1, 90.f }, 1920, 1080) == 1);
   CHECK(BannerQuarterTurns({ 0, 270.f }, 1920, 1080) == 3);
   CHECK(BannerQuarterTurns({ 1, -90.f }, 1920, 1080) == 3);
   CHECK(BannerQuarterTurns({ 1, 450.f }, 1920, 1080) == 1);
   CHECK_MSG(BannerQuarterTurns({ 1, 271.5f }, 1920, 1080) == 3, "a free angle rounds to a quarter");
   // Window mode, as ViewSetup::GetRotation: a landscape area turns 270 first.
   CHECK(BannerQuarterTurns({ 2, 0.f }, 1080, 1920) == 0);
   CHECK(BannerQuarterTurns({ 2, 0.f }, 1920, 1080) == 3);
   CHECK(BannerQuarterTurns({ 2, 90.f }, 1920, 1080) == 0);
   CHECK(BannerQuarterTurns({ 2, 180.f }, 1080, 1920) == 2);
   // From 10.9 RC1 VPX reports the turn it applied: window mode's 270 is already in it.
   CHECK(BannerQuarterTurns({ 2, 270.f, true }, 1920, 1080) == 3);
   CHECK(BannerQuarterTurns({ 2, 0.f, true }, 1920, 1080) == 0);
   CHECK(BannerQuarterTurns({ 2, 0.f, true }, 1080, 1920) == 0);
   CHECK(BannerQuarterTurns({ 1, 270.f, true }, 1920, 1080) == 3);
   CHECK_MSG(!(BannerView { 2, 0.f, true } == BannerView { 2, 0.f }), "a change of meaning is logged");

   double w = 0, h = 0;
   BannerPlayfieldSize(1, 1920, 1080, w, h);
   CHECK(w == 1080 && h == 1920);
   BannerPlayfieldSize(2, 1920, 1080, w, h);
   CHECK(w == 1920 && h == 1080);
   CHECK(BannerMaxWidth(0, 1920) == BANNER_MAX_WIDTH * 1920);
   CHECK(BannerMaxWidth(2, 1920) == BANNER_MAX_WIDTH * 1920);
   CHECK_MSG(BannerMaxWidth(1, 1080) == BANNER_MAX_WIDTH_TURNED * 1080, "turned, the playfield's width is the short side");
   CHECK(BannerMaxWidth(3, 1080) == BANNER_MAX_WIDTH_TURNED * 1080);
   CHECK(BANNER_MAX_WIDTH_TURNED > BANNER_MAX_WIDTH && BANNER_MAX_WIDTH_TURNED < 1);

   // A 300 x 40 banner at the bottom of a 1920 x 1080 area, 1x.
   CHECK((PlaceBanner(BannerPosition::Bottom, 0, 1920, 1080, 300, 40, 1) == BannerRect { 810, 1016, 300, 40 }));
   // Turned three quarters, the playfield's bottom is the area's right: 40 wide, 300 tall, 24 in
   // from the right edge, centred down it.
   CHECK((PlaceBanner(BannerPosition::Bottom, 3, 1920, 1080, 300, 40, 1) == BannerRect { 1920 - 24 - 40, 390, 40, 300 }));
   // One quarter: its bottom is the area's left.
   CHECK((PlaceBanner(BannerPosition::Bottom, 1, 1920, 1080, 300, 40, 1) == BannerRect { 24, 390, 40, 300 }));
   // Half: its bottom is the area's top.
   CHECK((PlaceBanner(BannerPosition::Bottom, 2, 1920, 1080, 300, 40, 1) == BannerRect { 810, 24, 300, 40 }));
   // Top, turned three quarters: the quarter line runs down the area at 3/4 of its width.
   CHECK((PlaceBanner(BannerPosition::Top, 3, 1920, 1080, 300, 40, 1) == BannerRect { 1920 * 0.25 - 10 - 40, 390, 40, 300 }));

   // The bitmap turn: the upright image's top left corner lands where the playfield's top left is.
   int u = -1, v = -1;
   BannerSourcePixel(0, 300, 40, 5, 7, u, v);
   CHECK(u == 5 && v == 7);
   // A quarter clockwise: the upright top left lands at the turned image's top right.
   BannerSourcePixel(1, 300, 40, 39, 0, u, v);
   CHECK(u == 0 && v == 0);
   // Three quarters: the upright top left lands at the turned image's bottom left.
   BannerSourcePixel(3, 300, 40, 0, 299, u, v);
   CHECK(u == 0 && v == 0);
   BannerSourcePixel(2, 300, 40, 299, 39, u, v);
   CHECK(u == 0 && v == 0);
   // Every pixel of a turned image comes from inside the upright one.
   bool inside = true;
   for (int q = 0; q < 4; q++)
   {
      const int ow = q % 2 ? 40 : 300, oh = q % 2 ? 300 : 40;
      for (int y = 0; y < oh; y++)
         for (int x = 0; x < ow; x++)
         {
            BannerSourcePixel(q, 300, 40, x, y, u, v);
            inside = inside && u >= 0 && v >= 0 && u < 300 && v < 40;
         }
   }
   CHECK(inside);
}

}

int main()
{
   TestLatchKeepsOnlyTheLatest();
   TestNoSessionNoticeAfterFiveSeconds();
   TestRefusalReasonIsTheSupportText();
   TestTransitionsOnly();
   TestQuickReconnectIsNotATransition();
   TestLossIsCountedFromTheLoss();
   TestHiddenPostsNothingAndRepostsAfter();
   TestShowStatusOffPostsNothing();
   TestNewTableShowsTheCurrentStateOnce();
   TestDescribe();
   TestMarker();
   TestWarningRefreshesOnTheInterval();
   TestNoDataGraceInGame();
   TestNoDataRunCountsByTime();
   TestOnlyWarningsRefresh();
   TestRomGameIsQuiet();
   TestEndOfGameCurrentWarning();
   TestNoWarningNoEndNotice();
   TestNoDataNeverStartsAGame();
   TestNoGameDeferredAfterReconnect();
   TestRomGameLostBound();
   TestAuthoredGameFollowsTheScript();
   TestGameBetweenFrames();
   TestLostDuringGameIsReported();
   TestAuthoredEndSettles();
   TestEndSummaryCanBeTakenDown();
   TestSettings();
   TestTableEndedClearsTheGame();
   TestDescribeEarlier();
   TestPinMameHint();
   TestBanner();
   TestBannerSitsAtTheBottom();
   TestBannerTopSitsAboveVpxNotices();
   TestBannerTurnsWithTheView();
   return ScorbitTest::Summary("status_notice_test");
}
