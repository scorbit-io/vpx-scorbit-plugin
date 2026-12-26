// license:GPLv3+

#pragma once

// Everything the socket worker needs to know about the running game, captured
// on the Visual Pinball API thread and read back from the worker thread.
//
// The worker must never touch the plugin bus: VPX fires an async callback
// before erasing it, so a nested pump can run a callback twice. So the API
// thread pushes here (romId when the emulating controller changes, table path
// and player state on game start and end, one tick per rendered frame) and the
// worker only reads: the declaration through the Declare latch, frames through
// the tap's seqlock, the rest through atomics. Neither thread waits on the other.
//
// The same rule is why log lines from the worker are queued rather than
// written: LoggingPlugin makes no thread safety promise, so the queue is
// drained back on the API thread. Status comes back the same way, through a
// latch the API thread drains once per rendered frame into a notification.

#include "AuthoredTable.h"
#include "Diagnostics.h"
#include "DmdOverlay.h"
#include "DmdTap.h"
#include "GameQueue.h"
#include "MemoryBridge.h"
#include "ReadBack.h"
#include "SocketWorker.h"
#include "StatusBanner.h"
#include "StatusNotice.h"

#include "plugins/ControllerPlugin.h"
#include "plugins/VPXPlugin.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <utility>

namespace Scorbit
{

class VpxSessionSource final : public ISessionSource, public IOverlayTarget
{
public:
   // showStatus, statusNotices, statusBanner and statusBannerPosition read [Plugin.Scorbit] ShowStatus,
   // StatusNotices, StatusBanner and StatusBannerPosition; they are read every frame, so a change
   // applies at once (the position at the next alert).
   VpxSessionSource(const MsgPluginAPI* msgApi, uint32_t endpointId, VPXPluginAPI* vpxApi, DmdTap& tap, DmdOverlay& overlay,
      int (*showStatus)(), int (*statusNotices)(), int (*statusBanner)(), int (*statusBannerPosition)());
   ~VpxSessionSource() override;

   VpxSessionSource(const VpxSessionSource&) = delete;
   VpxSessionSource& operator=(const VpxSessionSource&) = delete;

   // API thread only. Empty means no game.
   void SetRomId(const std::string& romId);

   // Between VPX's OnGameStart and OnGameEnd, for every table, with or without PinMAME.
   bool PlayerRunning() const { return m_playerRunning; }

   // API thread only: the table script's Scorbit.Declare (SB-5990). The script runs before
   // OnGameStart, so the id is kept until the game ends and goes out with the paths captured
   // there; a later call goes out at once. While a ROM runs, the ROM wins and this is ignored.
   void DeclareMachine(const std::string& machineId);
   const AuthoredTable& Authored() const { return m_authored; }
   // The uuid the script declared, or "" while a ROM runs: the ROM wins and the uuid is never sent.
   std::string DeclaredMachineUuid() const { return m_romId.empty() ? m_authored.machineId : std::string(); }

   // API thread only: the table script's game calls, buffered until ScriptCommit. Dropped,
   // with one line per table, until an authored Declare can go out.
   void ScriptGameOp(const Wire::GameOp& op);
   // Queues the buffered ops for the worker as one or more Game batches.
   void ScriptCommit();
   // A script call refused for its arguments; logged once per table, never raised.
   void ScriptCallIgnored(const std::string& why);

   // API thread only. Builds the declaration and posts it to the worker when it
   // changed. Called per rendered frame and from the plugin's timer, so it stays
   // current while no frame renders.
   void UpdateDeclare();

   // API thread only. Writes out everything the worker logged since the last
   // call. Cheap when the queue is empty, which is almost always.
   void DrainLog();

   // Any thread. The socket worker's log sink.
   void PushLog(int level, const std::string& message);

   // The slice 2 memory reads, serviced here once per rendered frame. Owned here
   // so it outlives the socket worker, which is deleted first at unload.
   MemoryBridge& Memory() { return m_memory; }

   // The socket worker's half of the Status latch. Owned here for the same reason.
   StatusLatch& Status() { return m_statusLatch; }
   // The worker's half of the script's read-backs, likewise.
   ReadBackChannel& ReadBack() { return m_readBackChannel; }

   // API thread only: what Scorbit.Table reads, current as of the call. The status has
   // haveStatus false before the session's first Status.
   const StatusRecord& ScriptStatus();
   ReadBackState& ScriptReadBack();
   // API thread: the banner lost the alert it was showing (TickStatusBanner), so VPX's notice shows
   // the rest of its lifetime.
   void BannerLost(std::chrono::steady_clock::time_point now);
   // The request's id, or 0 when no daemon can answer it now.
   uint32_t ScriptRequestTopScores(const Wire::TopScoresRequest& request)
   {
      const uint32_t id = m_readBackChannel.Request(m_epoch, request, m_identity);
      m_readBack.NoteRequest(id);
      return id;
   }

   // Any thread: a diagnostic event for the daemon (Wire::DiagCode), deduplicated by DiagReporter.
   void ReportDiagnostic(uint16_t code, const std::string& text) { m_diag.Report(code, text); }

   // ISessionSource, worker thread.
   std::unique_ptr<DeclareSnapshot> TakeDeclare() override { return m_declares.Take(); }
   void GetFrame(FrameSnapshot& out) override;
   void GetSession(SessionSnapshot& out) override;
   void TakeGames(std::deque<GamePost>& out) override;
   DiagReporter* Diagnostics() override { return &m_diag; }

   // IOverlayTarget, worker thread.
   bool OverlaySurface() override { return m_overlay.HasSurface(); }
   Overlay::State::Upload OverlayUpload(const uint8_t* payload, size_t size) override { return m_overlay.Store(payload, size); }
   void OverlayControl(bool enable, uint32_t durationMs, bool forceTransition, bool disableTransition) override
   {
      m_overlay.Control(enable, durationMs, forceTransition, disableTransition);
   }
   void OverlayClear() override { m_overlay.Clear(); }
   const Overlay::Cache* OverlayRecord() override { return &m_overlay.Published(); }
   Overlay::Platform OverlayPlatform() override { return m_overlay.ShadingPlatform(); }
   uint64_t OverlayBaseSource() override { return m_overlay.BaseSource(); }

private:
   static void OnGameStart(const unsigned int msgId, void* userData, void* msgData);
   static void OnGameEnd(const unsigned int msgId, void* userData, void* msgData);
   static void OnPrepareFrame(const unsigned int msgId, void* userData, void* msgData);

   // What one thread knows of the tap. Each thread keeps its own.
   struct TapView
   {
      DmdTap::Frame latest;
      std::vector<uint8_t> scratch;
      bool hasSource = false;
      // DmdTap's own counter, which bumps on every source change including a
      // replacement whose geometry is identical. The wire carries its low 32 bits:
      // it counts source changes within one plugin load, so it would have to wrap
      // a u64 before that could hide one.
      uint64_t generation = 0;
   };
   // Pulls the tap and derives the source generation.
   static void Refresh(const DmdTap& tap, TapView& view);
   // API thread, once per rendered frame: notifications are drawn inside rendered
   // frames and timed from their push, so one pushed while none render expires unseen.
   void PostStatusNotice();
   // A [!] or [?] line just shown, as a diagnostic event; an all-well line is not reported.
   void ReportShown(uint16_t code, const std::string& text);
   // One notice action, to the banner where it can show, else to VPX's notice.
   void Present(const NoticeAction& action, const char* takenDownWhy, std::chrono::steady_clock::time_point now);
   // Moves a newly posted status into what the script reads and what the notifier has yet to see.
   void TakeStatus();
   // Every epoch bump: the table's read-backs belong to the table.
   void NewEpoch() { m_readBack.NewEpoch(m_epoch); }
   // API thread, once per rendered frame until PinMAME answers: the machine's address space.
   void QueryAddressSpace();
   // Machine id declared, paths captured, and no ROM running.
   bool AuthoredReady() const;

   // The playfield's view while a table plays, for turning the banner with it.
   BannerView ActiveView();
   // VPX reports the rotation it applies, not the view's setting.
   bool HostAppliesRotation() const;

   const MsgPluginAPI* const m_msgApi;
   const uint32_t m_endpointId;
   VPXPluginAPI* const m_vpxApi;
   DmdTap& m_tap;
   DmdOverlay& m_overlay;
   int (*const m_showStatus)();
   int (*const m_statusNotices)();
   int (*const m_statusBanner)();
   int (*const m_statusBannerPosition)();
   const unsigned int m_gameStartMsgId;
   const unsigned int m_gameEndMsgId;
   const unsigned int m_prepareFrameMsgId;
   const unsigned int m_readMemoryMsgId;
   const unsigned int m_writeMemoryMsgId;
   const unsigned int m_machineStateMsgId;
   const unsigned int m_displayFormatsMsgId;

   std::atomic<uint64_t> m_renderedFrame { 0 };
   std::atomic<bool> m_playerRunning { false };
   // A ROM is running in PinMAME: SetRomId's argument is not empty.
   std::atomic<bool> m_gameRunning { false };
   MemoryBridge m_memory;

   // API thread only.
   std::string m_romId;
   std::string m_tablePath;
   uint64_t m_epoch = 0;
   uint64_t m_identity = 0; // bumped on an identity change within an epoch
   TapView m_apiTap;
   DeclareSnapshot m_posted;
   bool m_havePosted = false;
   bool m_addressSpaceKnown = false;
   AuthoredTable m_authored;
   std::vector<Wire::GameOp> m_ops; // the script's calls since its last Commit
   // Once per table each, reset when the game ends.
   bool m_loggedRomWins = false;
   bool m_loggedDroppedOps = false;
   bool m_loggedIgnoredCall = false;

   // Committed batches, API thread to worker; when full it keeps the newest games.
   GameQueue m_games { MAX_QUEUED_GAME_OPS };
   bool m_loggedQueueDrop = false;

   Latch<DeclareSnapshot> m_declares;
   TapView m_workerTap; // worker only

   StatusLatch m_statusLatch;
   StatusNotifier m_notifier; // API thread only, as is the handle
   PinMameHint m_pinmameHint; // API thread only
   unsigned int m_noticeHandle = 0;
   std::chrono::steady_clock::time_point m_noticeUntil { }; // when VPX drops the notice the handle names
   bool m_bannerBlocked = false; // no window can cover VPX's display mode, read at table start
   bool m_bannerUnavailableLogged = false;
   std::string m_bannerAlert;                         // the text the banner shows, empty when none
   std::chrono::steady_clock::time_point m_bannerShownAt { };
   BannerView m_loggedView { -1, 0.f };  // logged when it changes, to read a rig's rotation from the log
   StatusRecord m_scriptStatus;                    // API thread only
   std::unique_ptr<StatusRecord> m_statusPending;  // taken for the script, not yet shown to the notifier

   ReadBackChannel m_readBackChannel;
   ReadBackState m_readBack; // API thread only
   DiagReporter m_diag;

   std::mutex m_logMutex;
   std::deque<std::pair<int, std::string>> m_logQueue;
   uint64_t m_logDropped = 0;
};

}
