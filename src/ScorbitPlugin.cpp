// license:GPLv3+

#include "common.h"
#include "BindingInstall.h"
#include "DmdTap.h"
#include "DmdOverlay.h"
#include "PluginFolder.h"
#include "ProcessArgs.h"
#include "QuitHook.h"
#include "ScriptBinding.h"
#include "SocketWorker.h"
#include "StatusWindow.h"
#include "VpxSessionSource.h"

#include "plugins/ControllerPlugin.h"
#include "pinmame/PinMAMEPlugin.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>

using namespace PinballPlugin::Controller;

namespace Scorbit {

LPI_IMPLEMENT_CPP

// Identity the plugin sends in Hello, baked in by CMakeLists.txt.
#ifndef SCORBIT_PLUGIN_VERSION
#define SCORBIT_PLUGIN_VERSION "0.0.0"
#endif
#ifndef SCORBIT_VPX_PLUGIN_API_COMMIT
#define SCORBIT_VPX_PLUGIN_API_COMMIT ""
#endif
#ifndef SCORBIT_BINDING_FILE
#define SCORBIT_BINDING_FILE "scorbit.vbs"
#endif


// The socket worker cannot log from its own thread, so its lines are drained
// here, along with the Declare and overlay work the API thread owns.
static constexpr double LOG_DRAIN_INTERVAL = 0.25;

static const MsgPluginAPI* msgApi = nullptr;
static VPXPluginAPI* vpxApi = nullptr;

// Adds the bundled table-script binding to <prefPath>/scripts, where GetTextFile finds it, before
// any table script runs (docs/vbs-sdk.md). Add-only, and a failure only costs tables the shared copy.
static void InstallTableBinding()
{
   VPXInfo info { };
   if (vpxApi != nullptr)
      vpxApi->GetVpxInfo(&info);
   const std::filesystem::path folder = PluginFolder();
   if (info.prefPath == nullptr || folder.empty())
   {
      LOGW("binding: "s + SCORBIT_BINDING_FILE + " not installed, " + (folder.empty() ? "the plugin's folder is unknown" : "VPX reports no preferences folder"));
      return;
   }
   const std::filesystem::path scripts = std::filesystem::path(info.prefPath) / "scripts";
   const BindingInstallResult r = InstallBinding(folder / SCORBIT_BINDING_FILE, scripts);
   switch (r.outcome)
   {
   case BindingInstall::Added: LOGI("binding: added "s + SCORBIT_BINDING_FILE + " to " + scripts.string()); break;
   case BindingInstall::Present: LOGI("binding: "s + SCORBIT_BINDING_FILE + " already in " + scripts.string() + ", left as it is"); break;
   default: LOGW("binding: "s + SCORBIT_BINDING_FILE + " not installed, " + r.detail); break;
   }
}

static uint32_t endpointId = 0;
static unsigned int getVpxApiId = 0;

static std::unique_ptr<CtrlItemConsumer<ControllerDef>> controllers;

// Raw pointers on purpose: a static unique_ptr would run the destructors from
// __cxa_finalize when the host exits without unloading plugins (e.g. the signal
// handler exit path). ~DmdTap joins a thread and unsubscribes through the host API,
// and ~SocketWorker joins the transport thread. Abnormal exits leak instead; normal
// unload deletes below.
static DmdTap* dmdTap = nullptr;
static DmdOverlay* dmdOverlay = nullptr;
static VpxSessionSource* vpxSession = nullptr;
static SocketWorker* socketWorker = nullptr;
static std::atomic<bool> logDrainActive { false };

static string currentRomId;
static uint32_t pinmameEndpointId = 0;

MSGPI_STRING_VAL_SETTING(setDmdDump, "dmdDumpFile", "DMD dump file",
   "Write captured DMD frames to this file as dmddump text (one hex digit per pixel), empty to disable", false, "", 1024);
MSGPI_STRING_VAL_SETTING(setOverlayDrop, "overlayDropDir", "Overlay drop directory",
   "Demo: watch this directory for overlay.bin / overlay-ctl.bin (raw probe payloads) and display them, empty to disable", false, "", 1024);
// The probe firmware's settings and defaults: on, a sparkle band 8 columns wide, one column every
// 10 ms. A control message can still force or skip the transition for that show or hide.
MSGPI_BOOL_VAL_SETTING(setOverlayTransitions, "OverlayTransitions", "Overlay transitions",
   "Sweep a DMD overlay in and out with a sparkle band, as the Scorbit DMD probe does", true, true);
MSGPI_INT_VAL_SETTING(setOverlayTransitionEffect, "OverlayTransitionEffect", "Overlay transition effect",
   "The overlay transition: 1 sparkle, 2 bar, 3 meteor, 4 glow, 5 line, 6 ticker (the overlay slides)", true, 1, 6, 1);
MSGPI_INT_VAL_SETTING(setOverlayTransitionPace,"OverlayTransitionPace", "Overlay transition pace",
   "Milliseconds the overlay transition takes to cross one DMD column", true, 1, 254, 10);
MSGPI_INT_VAL_SETTING(setOverlayTransitionWidth, "OverlayTransitionWidth", "Overlay transition width",
   "Width of the overlay transition's band in DMD columns, 0 for no transition", true, 0, 16, 8);
MSGPI_STRING_VAL_SETTING(setSocketPath, "socketPath", "Scorbit VPX Helper socket",
   "Local socket the Scorbit VPX Helper listens on, empty for the per-user default", false, "", 1024);
MSGPI_BOOL_VAL_SETTING(setShowStatus, "ShowStatus", "Show status",
   "Show Scorbit status notifications, in a session or out of one", true, true);
// Off by default: no corner of a full-bleed table is guaranteed free (docs/status-window.md).
MSGPI_INT_VAL_SETTING(setStatusCorner, "StatusCorner", "Status light corner",
   "Show the status light in this screen corner, 0 off, 1 top left, 2 top right, 3 bottom left, 4 bottom right", true, 0, 4, 0);
// 1: a notice would cover the playfield mid-game, where nothing is actionable (docs/status-notices.md).
MSGPI_INT_VAL_SETTING(setStatusNotices, "StatusNotices", "Status notices",
   "Show status notices: 0 never (the status light only), 1 outside a game, plus one at the end of a game that had a warning, 2 always", true, 0, 2, 1);
// The banner draws alerts readably over a lit playfield; 0 keeps VPX's own notice (docs/status-banner.md).
MSGPI_INT_VAL_SETTING(setStatusBanner, "StatusBanner", "Status banner",
   "Show status alerts as a banner: 1 a banner in the playfield (default), 0 VPX's own notice", true, 0, 1, 1);
// Bottom: during play the eye is on the upper and middle playfield (docs/status-banner.md).
MSGPI_INT_VAL_SETTING(setStatusBannerPosition, "StatusBannerPosition", "Status banner position",
   "Where the status banner shows: 0 the bottom of the playfield (default), 1 the top, above VPX's notices", true, 0, 1, 0);
MSGPI_INT_VAL_SETTING(setStatusOpacity, "StatusOpacity", "Status light opacity",
   "How strongly the status light draws, in percent", true, 10, 100, 100);

static void FilterControllers(std::vector<ControllerDef>& items)
{
   std::erase_if(items, [](const ControllerDef& def)
      { return def.gameId == nullptr || !std::string_view(def.gameId).starts_with(PMPI_GAMEID_PREFIX); });
}

static LightView statusLight;
static uint32_t statusClaims = 0;
static bool statusUnavailableLogged = false;
static std::string statusLightFailed;  // why the light could not show in this game, for code 3

// API thread. The status light shows while any table plays, PinMAME or not, and follows its
// settings mid-game; called every tick, so a change applies within one.
static void ApplyStatusWindow()
{
   const auto now = std::chrono::steady_clock::now();
   const bool bannerLost = TickStatusBanner(false);
   if (vpxSession == nullptr)
      return;
   // Every tick, as the tick itself can find the banner gone with no notice due; reported once.
   if (const char* why = StatusBannerUnavailable())
      vpxSession->ReportDiagnostic(Wire::DIAG_BANNER_UNAVAILABLE, why);
   if (bannerLost)
      vpxSession->BannerLost(now);
   // Followed while hidden too, so the light never comes back showing a stale state.
   const StatusRecord& record = vpxSession->ScriptStatus();
   statusLight = LightFor(record, now, statusLight);
   const int corner = (vpxSession->PlayerRunning() && setShowStatus_Get()) ? setStatusCorner_Get() : 0;
   // The worker counts claims as they are made, so one is never mistaken for one made before.
   const uint32_t claims = vpxSession->ScriptReadBack().Claims();
   const bool claimed = claims != statusClaims && corner != 0;
   statusClaims = claims;
   if (UpdateStatusWindow(corner, statusLight, setStatusOpacity_Get() / 100.0, claimed, CaptionFor(record, now)))
      LOGI("Status light: corner "s + std::to_string(corner));
   else if (const char* why = corner != 0 && !statusUnavailableLogged ? StatusWindowUnavailable() : nullptr)
   {
      LOGI("Status light unavailable, notifications only: "s + why);
      statusUnavailableLogged = true;
   }
   // While a table plays, so the chooser's hidden light is not a change. A failure holds for the
   // game: the light is released whenever the daemon hides it, which clears the platform's reason.
   if (!vpxSession->PlayerRunning())
      statusLightFailed.clear();
   else
   {
      if (const char* why = corner != 0 ? StatusWindowUnavailable() : nullptr)
         statusLightFailed = why;
      vpxSession->ReportDiagnostic(Wire::DIAG_STATUS_WINDOW_MODE, corner == 0 ? "light off"s
            : !statusLightFailed.empty()     ? "unavailable: "s + statusLightFailed
                                             : "light corner "s + std::to_string(corner));
   }
}

// API thread. Reschedules itself for the plugin's lifetime, so a line the
// transport thread queued is written out whether or not a table is running.
static void DrainSocketLog(void*)
{
   if (!logDrainActive)
      return;
   if (vpxSession != nullptr)
   {
      vpxSession->DrainLog();
      // Display changes while no frame renders (table chooser, a paused game) still re-declare.
      vpxSession->UpdateDeclare();
   }
   ApplyStatusWindow();
   if (dmdOverlay != nullptr)
      dmdOverlay->DrainPending();
   msgApi->RunOnMainThread(endpointId, LOG_DRAIN_INTERVAL, DrainSocketLog, nullptr);
}

// The daemon is the Scorbitron: it reads the game from memory and frames and talks to
// Scorbit. The plugin only tells it which ROM is running and where its display is.
static void OnControllersChanged()
{
   string romId;
   uint32_t controllerEndpointId = 0;
   controllers->With([&](const std::vector<ControllerDef>& items)
   {
      if (!items.empty())
      {
         const ControllerDef& controller = items.front();
         romId = string(controller.gameId).substr(strlen(PMPI_GAMEID_PREFIX));
         controllerEndpointId = controller.endpointId;
      }
   });

   if (romId == currentRomId && controllerEndpointId == pinmameEndpointId)
      return;

   currentRomId = romId;
   pinmameEndpointId = controllerEndpointId;

   // Re-filter the display source for the controller that is now emulating
   if (dmdTap)
      dmdTap->SetController(pinmameEndpointId);
   if (dmdOverlay)
      dmdOverlay->SetController(pinmameEndpointId);
   if (vpxSession)
      vpxSession->SetRomId(romId);

   LOGI(romId.empty() ? "Game ended"s : "New game: romId="s + romId);
}

}

using namespace Scorbit;

MSGPI_EXPORT void MSGPIAPI ScorbitPluginUnload();

// VPX's application quit exits without unloading plugins, so static teardown would run
// against a half-finished process. Unload while the process is still whole (SB-5039).
static bool unloadingAtQuit = false;

static void UnloadOnQuit()
{
   if (msgApi == nullptr)
      return;
   LOGI("Scorbit plugin unloading at quit: VPX did not unload it"s);
   unloadingAtQuit = true;
   ScorbitPluginUnload();
}

MSGPI_EXPORT void MSGPIAPI ScorbitPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api)
{
   msgApi = api;
   endpointId = sessionId;
   unloadingAtQuit = false;
   LPISetup(endpointId, msgApi);
   LOGI("Scorbit plugin loading"s);
   InstallQuitHook(UnloadOnQuit);

   msgApi->BroadcastMsg(endpointId, getVpxApiId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_MSG_GET_API), &vpxApi);

   // Before any table loads, so a table's script finds the binding on its first run.
   InstallTableBinding();

   msgApi->RegisterSetting(endpointId, &setDmdDump);
   msgApi->RegisterSetting(endpointId, &setOverlayDrop);
   msgApi->RegisterSetting(endpointId, &setOverlayTransitions);
   msgApi->RegisterSetting(endpointId, &setOverlayTransitionEffect);
   msgApi->RegisterSetting(endpointId, &setOverlayTransitionPace);
   msgApi->RegisterSetting(endpointId, &setOverlayTransitionWidth);
   msgApi->RegisterSetting(endpointId, &setSocketPath);
   msgApi->RegisterSetting(endpointId, &setShowStatus);
   msgApi->RegisterSetting(endpointId, &setStatusCorner);
   msgApi->RegisterSetting(endpointId, &setStatusNotices);
   msgApi->RegisterSetting(endpointId, &setStatusBanner);
   msgApi->RegisterSetting(endpointId, &setStatusBannerPosition);
   msgApi->RegisterSetting(endpointId, &setStatusOpacity);

   dmdTap = new DmdTap(msgApi, endpointId);
   {
      // A relative dump path is taken against the pref dir.
      std::filesystem::path dump = setDmdDump_Get();
      if (!dump.empty() && dump.is_relative() && vpxApi != nullptr)
      {
         VPXInfo info { };
         vpxApi->GetVpxInfo(&info);
         if (info.prefPath != nullptr)
            dump = std::filesystem::path(info.prefPath) / dump;
      }
      dmdTap->SetDumpFile(dump.string());
   }

   dmdOverlay = new DmdOverlay(msgApi, endpointId);
   {
      std::filesystem::path drop = setOverlayDrop_Get();
      if (!drop.empty() && drop.is_relative() && vpxApi != nullptr)
      {
         VPXInfo info { };
         vpxApi->GetVpxInfo(&info);
         if (info.prefPath != nullptr)
            drop = std::filesystem::path(info.prefPath) / drop;
      }
      dmdOverlay->SetDropDir(drop.string());
   }
   {
      const int effect = std::clamp(setOverlayTransitionEffect_Get(), static_cast<int>(Overlay::EFFECT_FIRST), static_cast<int>(Overlay::EFFECT_LAST));
      dmdOverlay->SetTransition({ setOverlayTransitions_Get() != 0, static_cast<Overlay::Effect>(effect),
         static_cast<uint32_t>(setOverlayTransitionPace_Get()), static_cast<uint32_t>(setOverlayTransitionWidth_Get()) });
   }

   // The daemon listens and the plugin connects, so this starts whether or not
   // a daemon is running and retries once a second until one is.
   vpxSession = new VpxSessionSource(msgApi, endpointId, vpxApi, *dmdTap, *dmdOverlay, &setShowStatus_Get, &setStatusNotices_Get, &setStatusBanner_Get, &setStatusBannerPosition_Get);
   // VPX loaded another settings file than its own: support should look there, not in VPinballX.ini.
   if (const std::string ini = IniOverrideFileName(ProcessArguments()); !ini.empty())
   {
      LOGI("VPX settings file from -Ini: "s + ini);
      vpxSession->ReportDiagnostic(Wire::DIAG_INI_OVERRIDE, ini);
   }
   // Before the table script runs, which is when its CreateObject is resolved.
   const bool scriptBinding = RegisterScriptBinding(msgApi, endpointId, vpxSession);
   {
      SocketWorkerConfig cfg;
      cfg.authoredTables = scriptBinding;
      cfg.socketPath = setSocketPath_Get();
      cfg.pluginVersion = SCORBIT_PLUGIN_VERSION;
      cfg.pluginApiCommit = SCORBIT_VPX_PLUGIN_API_COMMIT;
      socketWorker = new SocketWorker(*vpxSession, cfg,
         [](int level, const std::string& message) { vpxSession->PushLog(level, message); },
         &vpxSession->Memory(), vpxSession, &vpxSession->Status(), &vpxSession->ReadBack());
      socketWorker->Start();
   }
   logDrainActive = true;
   msgApi->RunOnMainThread(endpointId, LOG_DRAIN_INTERVAL, DrainSocketLog, nullptr);

   controllers = std::make_unique<CtrlItemConsumer<ControllerDef>>(msgApi, endpointId, CTLPI_CONTROLLERS_GET_MSG, CTLPI_CONTROLLERS_ON_CHG_MSG,
      [](std::vector<ControllerDef>& items) { FilterControllers(items); }, nullptr, []() { OnControllersChanged(); });

   LOGI("Scorbit plugin loaded "s + SCORBIT_PLUGIN_VERSION);

   controllers->Subscribe();
}

MSGPI_EXPORT void MSGPIAPI ScorbitPluginUnload()
{
   if (msgApi == nullptr)
      return;
   LOGI("Scorbit plugin unloading"s);
   RemoveQuitHook();
   // The tick stops first, so nothing rebuilds the light after its last flush.
   logDrainActive = false;
   UpdateStatusWindow(0, { }, 1, false, { });
   TickStatusBanner(true);
   // Withdrawing the override broadcasts a display-source change. At quit, a colorizer
   // restarts its thread on it and exit() then deadlocks joining that thread (SB-5801).
   // Detach first: unsubscribing the controllers below would otherwise withdraw it
   // through OnControllersChanged. The process is ending, so the override stays
   // published and the object is left to the OS.
   if (unloadingAtQuit)
      dmdOverlay->Detach();

   // Joins the transport thread, so nothing reads vpxSession or dmdTap after
   // this returns. Bye goes out from the worker as it leaves its serve loop.
   delete socketWorker;
   socketWorker = nullptr;
   msgApi->FlushPendingCallbacks(endpointId);

   controllers->Unsubscribe();
   controllers = nullptr;
   UnregisterScriptBinding(unloadingAtQuit);
   delete vpxSession;
   vpxSession = nullptr;
   if (!unloadingAtQuit)
      delete dmdOverlay;
   dmdOverlay = nullptr;
   delete dmdTap;
   dmdTap = nullptr;

   currentRomId.clear();
   pinmameEndpointId = 0;

   // Unsubscribing the controllers above can queue a deferred overlay withdrawal after
   // the first flush. Run it now, while this library is still loaded; it finds the
   // overlay gone and returns.
   msgApi->FlushPendingCallbacks(endpointId);

   msgApi->ReleaseMsgID(getVpxApiId);
   vpxApi = nullptr;
   msgApi = nullptr;
}
