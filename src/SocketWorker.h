// license:GPLv3+

#pragma once

// The plugin side of the Scorbit transport: one thread that owns one socket.
//
// The daemon listens on a user-scoped local socket and this connects to it,
// says Hello, Declares what the table is showing, and then answers the
// daemon's requests until either side hangs up. Nothing here touches the
// Visual Pinball plugin bus: posting to the bus from a worker is unsafe
// because ProcessAsyncCallbacks fires a timer before erasing it, so a nested
// pump can run a callback twice. Everything the worker needs about the session
// is published into an ISessionSource by the API thread and read back without
// ever making the API thread wait.
//
// The dependency on Visual Pinball is therefore in VpxSessionSource, not here,
// which is what lets the worker run against a scripted peer in the tests.

#include "Diagnostics.h"
#include "Latch.h"
#include "MemoryBridge.h"
#include "OverlaidFrame.h"
#include "OverlayCache.h"
#include "OverlayState.h"
#include "ReadBack.h"
#include "StatusNotice.h"
#include "WireProtocol.h"
#include "WireDump.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace Scorbit
{

// The latest complete DMD frame, as the tap holds it.
struct FrameSnapshot
{
   // False when no conforming display source is selected, or when one is
   // selected but has not produced a frame yet. Both are steady states in
   // which no frame will be reported and the daemon must fail closed.
   bool hasSource = false;
   uint32_t frameId = 0;
   uint32_t generation = 0;
   uint16_t width = 0;
   uint16_t height = 0;
   uint8_t shades = 0;              // 4 or 16
   std::vector<uint8_t> pixels;     // width * height shade indices, row major
   uint64_t sourceId = 0;           // not on the wire: the display the frame was captured from
};

// What the plugin declares about itself, plus a counter the API thread bumps
// on a table start. The counter is not on the wire: it exists so a restart of
// the same table with the same display still re-sends Declare.
struct DeclareSnapshot
{
   Wire::Declare declare;
   uint64_t epoch = 0;
   // Not on the wire either: bumped whenever the overlay surface appears, goes or
   // moves to another source, which must re-Declare (wire protocol definition, slice 4) even when
   // nothing declared changes.
   uint64_t surfaceGeneration = 0;
   // Not on the wire: bumped by the API thread when the identity changes within an epoch, and
   // carried by each leaderboard request, so the worker loses only the old identity's.
   uint64_t identity = 0;

   bool operator==(const DeclareSnapshot&) const = default;
};

// Answers to Ping.
struct SessionSnapshot
{
   uint64_t renderedFrame = 0;
   bool playerRunning = false;
};

// One committed batch of an authored table's game calls (slice 5), tagged with the Declare
// epoch it was committed under, so a batch from a table that has since changed is dropped.
struct GamePost
{
   uint64_t epoch = 0;
   Wire::GameBatch batch;
};

// Everything the worker reads about the running game. Every method must be
// safe to call from the worker thread.
class ISessionSource
{
public:
   virtual ~ISessionSource() = default;

   // The latest declaration the API thread posted, once; null when nothing new arrived.
   virtual std::unique_ptr<DeclareSnapshot> TakeDeclare() = 0;
   virtual void GetFrame(FrameSnapshot& out) = 0;
   virtual void GetSession(SessionSnapshot& out) = 0;
   // Appends every batch committed since the last call to out, in commit order.
   virtual void TakeGames(std::deque<GamePost>& out) { }
   // Protocol 1.4: where the API thread reports diagnostic events; null sends none and Hello
   // does not advertise them. Must outlive the worker.
   virtual DiagReporter* Diagnostics() { return nullptr; }
};

// Where Overlay requests go (slice 4). Every method is called on the worker thread and
// must never wait on the API thread.
class IOverlayTarget
{
public:
   virtual ~IOverlayTarget() = default;

   // The controller publishes a display the plugin can composite on.
   virtual bool OverlaySurface() = 0;
   // The 0x23 payload, verbatim.
   virtual Overlay::State::Upload OverlayUpload(const uint8_t* payload, size_t size) = 0;
   // The 0x27 control, its transition bits decoded.
   virtual void OverlayControl(bool enable, uint32_t durationMs, bool forceTransition, bool disableTransition) = 0;
   // Session end: hidden, with no bitmap and no timer.
   virtual void OverlayClear() = 0;
   // Protocol 1.3: the published overlay and the platform it shades for, read on the worker to
   // compose the overlaid frame. Null: no overlaid frames are served.
   virtual const Overlay::Cache* OverlayRecord() { return nullptr; }
   virtual Overlay::Platform OverlayPlatform() { return Overlay::Platform::Unknown; }
   // The display the render path places the overlay on, 0 when none. The overlaid frame is
   // composed only when it is the display the identify frame was captured from.
   virtual uint64_t OverlayBaseSource() { return 0; }
};

enum LogLevel
{
   LOG_LEVEL_DEBUG = 0,
   LOG_LEVEL_INFO = 1,
   LOG_LEVEL_WARN = 2,
   LOG_LEVEL_ERROR = 3,
};

struct SocketWorkerConfig
{
   // Empty means the per-platform rendezvous path.
   std::string socketPath;
   // Empty means vpx.token beside the socket.
   std::string tokenPath;
   std::string pluginVersion;
   std::string pluginApiCommit;
   // The table-script bindings are registered: Hello advertises authored_tables, and, with a
   // read-back channel, leaderboards, players and player_pictures.
   bool authoredTables = false;
   // Where player pictures are copied; empty means DefaultPictureDirectory().
   std::string pictureDir;
   // The ROM game's bounds (docs/status-notices.md), as StatusNotifier's constants; tests shorten them.
   int noGameDeferMs = static_cast<int>(std::chrono::milliseconds(StatusNotifier::NO_GAME_DEFERRED).count());
   int romGameLostMs = static_cast<int>(std::chrono::milliseconds(StatusNotifier::ROM_GAME_LOST_AFTER).count());
   int noDataGraceMs = static_cast<int>(std::chrono::milliseconds(StatusNotifier::NO_DATA_GRACE).count());
};

class SocketWorker final
{
public:
   using LogFn = std::function<void(int level, const std::string& message)>;

   // memory, when given, serves the slice 2 reads and makes Hello advertise
   // memory_read. overlay, when given, serves Overlay and advertises overlay; status,
   // when given, serves Status and carries the session state to the API thread. Each
   // must outlive the worker. readBack, when given with authoredTables, serves the script's
   // read-backs (protocol 1.2).
   SocketWorker(ISessionSource& source, SocketWorkerConfig config, LogFn log, MemoryBridge* memory = nullptr,
      IOverlayTarget* overlay = nullptr, StatusLatch* status = nullptr, ReadBackChannel* readBack = nullptr);
   ~SocketWorker();

   SocketWorker(const SocketWorker&) = delete;
   SocketWorker& operator=(const SocketWorker&) = delete;

   // Starts the worker thread. Safe to call once.
   void Start();
   // Signals the thread and joins it. Idempotent; the destructor calls it.
   void Stop();

   // Any thread. True between HelloAck and the end of that session.
   bool Connected() const { return m_connected; }

   // Where the daemon is expected to be listening, per platform.
   static std::string DefaultSocketPath();
   // vpx.token beside the given socket path.
   static std::string DefaultTokenPath(const std::string& socketPath);

private:
   using Clock = std::chrono::steady_clock;

   void Worker();
   void Log(int level, const std::string& message) const;
   // Logs once per distinct message until the next successful session, so a
   // daemon that is not running does not fill the log at one line per second.
   void LogOnce(int level, const std::string& message);

   bool ReadToken(std::string& token);
   bool Connect();
   enum class ConnectOutcome { Connected, Stopped, NoSuchPath, Refused, NotAccepting, Failed };
   struct ConnectResult
   {
      ConnectOutcome outcome;
      int error; // errno, or a WSA code on Windows; 0 when there is none
   };
   // Connects a nonblocking socket, waiting in stop-aware slices for one that is in progress.
   ConnectResult ConnectNonBlocking(uintptr_t socket, const void* addr, int addrLen);
   std::string DescribeConnectFailure(const ConnectResult& result) const;
   // False only when the endpoint path is definitely absent.
   bool PathExists() const;
   void Disconnect();
   bool Handshake();
   void Serve();
   bool MaybeDeclare();
   // Sends the batches committed under the Declare last sent, drops older ones, and leaves
   // newer ones for after their Declare. False closes the session.
   bool SendGames();
   // HelloAck offered authored tables at a minor that carries them.
   bool AuthoredAllowed() const;
   // What Hello advertises.
   uint32_t OwnCapabilities() const;
   // A Declare naming a table that plays, not the chooser's empty one.
   bool TableActive() const;
   // The daemon can resolve the declared table: a ROM, or an authored machine it serves.
   bool TableIdentified() const;
   bool Identifies(const Wire::Declare& d) const;
   // A 1.2 read-back both sides offer; player_pictures also needs players.
   bool ReadBackAllowed(uint32_t capability) const;
   // Protocol 1.3: the daemon negotiated a minor that may ask for the overlaid frame.
   bool OverlaidAllowed() const;
   void AnswerOverlaid(const Wire::FrameRequest& req, const FrameSnapshot& snapshot, Wire::FrameReply& out);
   // Protocol 1.4: both sides offer diagnostic events at a minor that carries them.
   bool DiagnosticsAllowed() const;
   // Sends the diagnostic states this session has not been told and the queued status lines, or
   // drops the lines when the daemon does not take them. False closes the session.
   bool SendDiagnostics();
   // Sends the script's queued TopScoresRequests. False closes the session.
   bool SendTopScoresRequests();
   void PostScores(uint64_t epoch, uint32_t requestId, int result);
   void PostPlayers();
   // Session end or table switch: pending requests answer lost when lost is set, and the
   // players and their pictures go.
   void EndReadBacks(bool lost);
   // Answers lost every request queued and not yet sent, keeping admission open.
   void LoseQueuedRequests();
   // Moves what the source committed into m_games, giving each batch the next id.
   void TakeSourceGames();
   // Updates m_openGame for a batch the daemon acknowledged, taking the batch.
   void RetainAcknowledged(GamePost&& post);
   void DropOpenGame();
   // Pops m_games' front, keeping m_replayQueued in step.
   void PopGame();
   // Drops the replayed batches still queued: their game may no longer go to this table.
   void DiscardQueuedReplay();
   // Takes a newly posted declaration into m_current, if there is one.
   void TakeDeclare();
   bool Dispatch(const Wire::Message& msg);
   bool AnswerFrame(const Wire::Message& msg);
   bool AnswerPing(const Wire::Message& msg);
   bool AnswerSubscribe(const Wire::Message& msg);
   bool AnswerPoll(const Wire::Message& msg);
   bool AnswerReadDirect(const Wire::Message& msg);
   bool AnswerWrite(const Wire::Message& msg);
   bool AnswerNvRam(const Wire::Message& msg);
   bool AnswerOverlay(const Wire::Message& msg);
   bool AnswerStatus(const Wire::Message& msg);
   // Applies a Status to m_history: the ROM game's start and end, and the [!] count.
   void FollowGame(const Wire::Status& status, Clock::time_point now);
   // Ends the no data run in m_history, counting it if it lasted the grace and no Status did.
   void EndNoDataRun(Clock::time_point now);
   bool AnswerTopScores(const Wire::Message& msg);
   bool AnswerPlayers(const Wire::Message& msg);
   bool AnswerPlayerPicture(const Wire::Message& msg);
   // Hands the session state to the API thread, if anyone is listening.
   void PostStatus();
   void NoSession(const std::string& reason);
   // Sends the error for a bridge result other than Ok.
   bool SendMemoryError(const Wire::Message& msg, MemoryBridge::Result result);

   bool SendAll(const uint8_t* data, size_t size, int timeoutMs);
   // Not SendMessage: windows.h defines that as a macro expanding to SendMessageA
   // or SendMessageW, so the declaration and the definition textually disagree and
   // MSVC rejects the member. Renamed rather than #undef'd, because any later
   // include of windows.h would quietly put the macro back.
   // sensitive counts from the start of the payload.
   bool SendWireMessage(uint16_t type, uint16_t flags, uint32_t seq, const std::vector<uint8_t>& payload,
      const std::vector<Wire::SensitiveSpan>& sensitive = { });
   bool SendError(uint16_t type, uint32_t seq, uint16_t code, const std::string& reason);
   bool SendIdlePing();
   // Sends a request and pumps the socket until its response arrives, serving
   // any request that overtakes it. False closes the session.
   bool Exchange(uint16_t type, const std::vector<uint8_t>& payload, int timeoutMs, Wire::Message& reply,
      const std::vector<Wire::SensitiveSpan>& sensitive = { });
   // -1 error, 0 timeout, 1 readable.
   int WaitReadable(int timeoutMs);
   bool ReadExact(uint8_t* dst, size_t size, int timeoutMs);
   bool ReadMessage(Wire::Message& out, int timeoutMs);
   void Backoff();

   ISessionSource& m_source;
   MemoryBridge* const m_memory;
   IOverlayTarget* const m_overlay;
   StatusLatch* const m_status;
   ReadBackChannel* const m_readBack;
   const SocketWorkerConfig m_config;
   const LogFn m_log;
   const uint64_t m_instanceId;

   WireDump m_wireDump;
   std::string m_socketPath;
   std::string m_tokenPath;

   std::atomic<bool> m_running { false };
   std::atomic<bool> m_connected { false };
   std::thread m_thread;

   // Session state, worker thread only.
#ifdef _WIN32
   uintptr_t m_socket = ~static_cast<uintptr_t>(0);
#else
   int m_socket = -1;
#endif
   uint32_t m_seq = 0;
   // The latest declaration taken from the latch, kept across connections so a new
   // one re-declares it after HelloAck, and the one this connection last sent.
   DeclareSnapshot m_current;
   DeclareSnapshot m_declared;
   bool m_haveDeclared = false;
   // What HelloAck offered this connection.
   uint16_t m_peerMinor = 0;
   uint32_t m_peerCapabilities = 0;
   // Plugin-wide, so its overlay_seq survives reconnects; the daemon resends the sentinel anyway.
   Overlay::OverlaidComposer m_overlaid;
   bool m_loggedNoAuthored = false;      // once per connection
   // Batches taken from the source and not yet acknowledged, kept across connections.
   std::deque<GamePost> m_games;
   // The Declare epoch whose game_start the daemon acknowledged, 0 when no game is open. Across a
   // reconnect its unacknowledged tail is kept, behind the replayed m_openGame.
   uint64_t m_gameOpenEpoch = 0;
   // The open game's acknowledged batches, from its game_start, kept until its game_end so a
   // restarted daemon can be given the whole game again (SB-6326). Empty when none is retained.
   // Bounded on its own by MAX_QUEUED_GAME_OPS; its unacknowledged tail is bounded by the source.
   std::deque<GamePost> m_openGame;
   size_t m_openGameOps = 0;
   uint64_t m_openGameIdentity = 0;     // the declared identity its game_start was acknowledged under
   bool m_replayPending = false;         // replay it once this session's Declare has gone out
   size_t m_replayQueued = 0;            // replayed batches at the front of m_games, not yet acknowledged
   // Each batch's id is fixed when it is taken from the source, so a replay carries its own.
   uint32_t m_nextBatchId = 1;
   // Game outcomes already logged since the last Declare: error codes by bit, and bit 0 for
   // batches dropped because nothing authored was declared.
   uint32_t m_gameLogged = 0;
   bool m_loggedNvRam = false;           // NvRam is logged once per session
   std::map<uint16_t, std::string> m_diagSent;  // the diagnostic states this session was told
   Clock::time_point m_lastActivity { };
   std::string m_lastOnce;
   StatusRecord m_statusRecord;          // what was last posted to m_status
   // Kept here, not in the record, so the handshake's fresh record carries it on; copied into
   // every record posted. Lasts for the table: a new table ends its ROM game.
   StatusHistory m_history;
   // The table the history's ROM game belongs to, across sessions: Connect() forgets m_declared,
   // so a table changed during an outage is told apart here.
   DeclareSnapshot m_historyTable;
   bool m_haveHistoryTable = false;
   Clock::time_point m_sessionStart { };  // this session's HelloAck
   // Read-backs. Requests the script queued and not yet sent, kept until their table is declared;
   // and those sent, by id, with the epoch they were asked under.
   std::deque<TopScoresAsk> m_asks;
   std::map<uint32_t, uint64_t> m_pendingScores;
   uint32_t m_scoresLogged = 0;          // TopScoresRequest refusals logged, by code bit, per connection
   bool m_loggedPictureCopy = false;     // once per connection
   bool m_loggedPictureDir = false;      // once per plugin load: a refused directory stays refused
   bool m_loggedPictureSweep = false;    // once per plugin load
   PlayerTable m_players;
   bool m_playersSnapshotDue = false;    // the next Players is the connection's snapshot
   uint32_t m_claims = 0;                // PlayersPost::claims
};

}
