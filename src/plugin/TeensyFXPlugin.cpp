// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - VPX 10.9 plugin entry point: bridges the VPX plugin bus to the TeensyFX engine.
//
// Files (in the plugin folder):
//   cabinet_layout.json   the LED hardware (make it with: teensyfx-cli import-dof <Cabinet.xml> cabinet_layout.json)
//   packs/*.ledfx.json    effect packs, matched by rom / table name
// A pack named "<table file name>.ledfx.json" placed next to the table's .vpx takes precedence.

#include "plugins/VPXPlugin.h"
#include "plugins/B2SPluginEventStream.h"
#include "plugins/ControllerPlugin.h"
#include "plugins/LoggingPlugin.h"

#include "teensyfx/DofLoader.h"
#include "teensyfx/Engine.h"
#include "teensyfx/LedFx.h"
#include "teensyfx/Log.h"
#include "teensyfx/Util.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

using namespace std::string_literals;

namespace TeensyFX {

static const MsgPluginAPI* msgApi = nullptr;
static VPXPluginAPI* vpxApi = nullptr;
static uint32_t endpointId = 0;
static unsigned int onGameStartId = 0;
static unsigned int onGameEndId = 0;
static bool gameRunning = false;
static std::unique_ptr<teensyfx::Engine> engine;
static std::string currentRom;
static teensyfx::CabinetLayout currentLayout;
static teensyfx::dof::ConfigCache dofCache;
static std::thread legacyLoader;
static std::atomic<int> legacyGeneration { 0 };

LPI_USE_CPP();
#define LOGI TeensyFX::LPI_LOGI_CPP
#define LOGW TeensyFX::LPI_LOGW_CPP
#define LOGE TeensyFX::LPI_LOGE_CPP
LPI_IMPLEMENT_CPP

///////////////////////////////////////////////////////////////////////////////
// Settings (F12 > Plugin Settings > TeensyFX), applied live to the engine

static teensyfx::EngineSettings& Live() { return engine->Settings(); }

static float GetBrightness() { return Live().brightness; }
static void SetBrightness(float v) { Live().brightness = v; }
static float GetGamma() { return Live().gamma; }
static void SetGamma(float v) { Live().gamma = v; }
static float GetLegacyMix() { return Live().legacyMix; }
static void SetLegacyMix(float v) { Live().legacyMix = v; }
static float GetFallbackMix() { return Live().fallbackMix; }
static void SetFallbackMix(float v) { Live().fallbackMix = v; }
static float GetEffectsMix() { return Live().effectsMix; }
static void SetEffectsMix(float v) { Live().effectsMix = v; }
static int GetFps() { return Live().fps; }
static void SetFps(int v) { Live().fps = v; }
static int GetTestPattern() { return Live().testPattern; }
static void SetTestPattern(int v) { Live().testPattern = v; }

static const char* testPatternNames[] = { "Off", "Zone colors", "Chase (orientation)", "Red / green / blue", "White" };

MSGPI_FLOAT_SETTING(brightnessProp, "Brightness", "Brightness", "Overall LED brightness", true, 0.f, 1.f, 0.05f, 1.f, GetBrightness, SetBrightness);
MSGPI_FLOAT_SETTING(gammaProp, "Gamma", "Gamma", "Output gamma: 1 = linear like DOF, higher makes dim colors darker", true, 1.f, 3.f, 0.1f, 1.f, GetGamma, SetGamma);
MSGPI_FLOAT_SETTING(legacyMixProp, "LegacyMix", "Legacy DOF effects", "Strength of the table's DOF config effects (layer 0)", true, 0.f, 1.f, 0.05f, 1.f, GetLegacyMix, SetLegacyMix);
MSGPI_FLOAT_SETTING(fallbackMixProp, "FallbackMix", "Generic effects", "Strength of the generic effects used when a table has no pack (layer 1)", true, 0.f, 1.f, 0.05f, 1.f, GetFallbackMix, SetFallbackMix);
MSGPI_FLOAT_SETTING(effectsMixProp, "EffectsMix", "Pack effects", "Strength of the table's .ledfx pack effects (layer 2)", true, 0.f, 2.f, 0.05f, 1.f, GetEffectsMix, SetEffectsMix);
MSGPI_INT_SETTING(fpsProp, "FPS", "Frame rate", "LED updates per second", true, 30, 120, 60, GetFps, SetFps);
MSGPI_ENUM_SETTING(testPatternProp, "TestPattern", "Test pattern", "Hardware test patterns (replace all effects while active)", true, 0, 5, testPatternNames, 0, GetTestPattern, SetTestPattern);
MSGPI_STRING_VAL_SETTING(portProp, "ComPort", "COM port", "Teensy serial port, empty = use cabinet_layout.json", true, "", 64);

static MsgSettingDef* const allProps[] = { &brightnessProp, &gammaProp, &legacyMixProp, &fallbackMixProp, &effectsMixProp, &fpsProp, &testPatternProp, &portProp };

///////////////////////////////////////////////////////////////////////////////
// Helpers

static std::filesystem::path PluginFolder()
{
#ifdef _WIN32
   HMODULE hm = nullptr;
   GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&PluginFolder), &hm);
   wchar_t buf[MAX_PATH * 4] = {};
   GetModuleFileNameW(hm, buf, static_cast<DWORD>(std::size(buf)));
   return std::filesystem::path(buf).parent_path();
#else
   Dl_info info {};
   dladdr(reinterpret_cast<void*>(&PluginFolder), &info);
   return std::filesystem::path(info.dli_fname ? info.dli_fname : ".").parent_path();
#endif
}

// Notifications must be pushed from the main thread
static void Notify(const std::string& message)
{
   if (msgApi == nullptr)
      return;
   auto* copy = new std::string(message);
   msgApi->RunOnMainThread(endpointId, 0.0, [](void* userData)
      {
         std::unique_ptr<std::string> msg(static_cast<std::string*>(userData));
         if (vpxApi)
            vpxApi->PushNotification(msg->c_str(), 4000);
      }, copy);
}

struct TableInfo
{
   std::string path;
   std::string name; // file name without extension
};

static TableInfo GetTable()
{
   TableInfo t;
   VPXTableInfo info {};
   vpxApi->GetTableInfo(&info);
   t.path = info.path ? info.path : "";
   t.name = teensyfx::PathToUtf8(teensyfx::PathFromUtf8(t.path).stem());
   return t;
}

// Layer 0: builds the table's DOF effects on a worker thread (the config file is large), then hands them to the engine
static void WaitLegacyLoader()
{
   if (legacyLoader.joinable())
      legacyLoader.join();
}

static void SelectLegacy()
{
   WaitLegacyLoader();
   if (currentLayout.dof.Empty())
   {
      LOGI("DOF layer: no \"dof\" section in cabinet_layout.json, DOF table effects are off");
      engine->SetLegacy(nullptr);
      return;
   }
   const int gen = ++legacyGeneration;
   legacyLoader = std::thread([gen, layout = currentLayout, rom = currentRom, table = GetTable().name]()
      {
         const auto start = std::chrono::steady_clock::now();
         teensyfx::dof::LegacyResult r = dofCache.Build(layout.dof, layout, rom, table);
         const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
         if (gen != legacyGeneration || !engine)
            return;
         for (const std::string& line : r.info)
            LOGI("DOF layer: "s + line);
         for (const std::string& w : r.report.warnings)
            LOGW("DOF layer: "s + w);
         if (r.runtime)
            LOGI("DOF layer: "s + std::to_string(r.report.effects) + " effects for '" + r.configName + "' (" + std::to_string(r.report.skipped) + " skipped), loaded in "
               + std::to_string(ms) + " ms");
         else
            LOGI("DOF layer: no DOF effects for '"s + r.configName + "' on the TeensyFX zones");
         engine->SetLegacy(r.runtime);
      });
}

static void SelectPack()
{
   const TableInfo table = GetTable();
   std::shared_ptr<const teensyfx::LedFxPack> pack;
   // 1. "<table>.ledfx.json" next to the table
   if (!table.path.empty())
   {
      const auto beside = teensyfx::PathFromUtf8(table.path).replace_extension(".ledfx.json");
      std::error_code ec;
      if (std::filesystem::exists(beside, ec))
      {
         // A pack beside the table applies regardless of its match section
         auto p = std::make_shared<teensyfx::LedFxPack>();
         teensyfx::ParseReport report;
         if (teensyfx::LoadLedFxFile(teensyfx::PathToUtf8(beside), *p, report))
            pack = p;
         else
            LOGW("Pack "s + teensyfx::PathToUtf8(beside) + " not loaded: " + report.error);
         for (const std::string& w : report.warnings)
            LOGW("Pack "s + teensyfx::PathToUtf8(beside) + ": " + w);
      }
   }
   // 2. Plugin packs folder, matched by rom / table name
   if (!pack)
   {
      teensyfx::PackLibrary lib;
      lib.ScanFolder(teensyfx::PathToUtf8(PluginFolder() / "packs"));
      lib.ScanFolder(teensyfx::PathToUtf8(PluginFolder() / "cache"));
      pack = lib.FindBest(currentRom, table.name, "");
   }
   if (pack)
      LOGI("Pack for rom '"s + currentRom + "' / table '" + table.name + "': " + pack->name);
   else
      LOGI("No pack for rom '"s + currentRom + "' / table '" + table.name + "'");
   engine->SetPack(pack);
   SelectLegacy();
}

///////////////////////////////////////////////////////////////////////////////
// Game events

static std::unique_ptr<PinballPlugin::Controller::CtrlItemConsumer<ControllerDef>> controllers;
static std::unique_ptr<B2SPluginEventStream> eventStream;

static void SetupEvents()
{
   eventStream = nullptr;
   if (!gameRunning || !engine || !engine->IsRunning())
      return;
   const ControllerDef controller = controllers->With([](const std::vector<ControllerDef>& items) { return items.empty() ? ControllerDef {} : items.front(); });
   const std::string rom = controller.gameId ? std::string(PinballPlugin::Controller::CtrlGetGameKey(controller.gameId)) : std::string();
   if (rom != currentRom)
   {
      currentRom = rom;
      SelectPack();
   }
   if (controller.endpointId != 0)
      eventStream = std::make_unique<B2SPluginEventStream>(msgApi, endpointId, controller, [](char type, int index, int value)
         {
            if (engine)
               engine->Events().Push(type, index, value);
         });
}

static void MSGPIAPI OnGameStart(const unsigned int, void*, void*)
{
   gameRunning = true;
   currentRom.clear();
   const auto layoutPath = PluginFolder() / "cabinet_layout.json";
   teensyfx::CabinetLayout layout;
   std::string error;
   if (!layout.LoadFile(teensyfx::PathToUtf8(layoutPath), error))
   {
      LOGE("Cannot load the cabinet layout: "s + error);
      Notify("TeensyFX: cabinet_layout.json missing or invalid, see the log");
      return;
   }
   const std::string port = teensyfx::Trim(portProp_Get());
   currentLayout = layout;
   engine->Start(layout, port);
   SelectPack();
   SetupEvents();
}

static void MSGPIAPI OnGameEnd(const unsigned int, void*, void*)
{
   gameRunning = false;
   eventStream = nullptr;
   ++legacyGeneration;
   WaitLegacyLoader();
   if (engine)
   {
      engine->Stop(); // clears the LEDs
      engine->SetPack(nullptr);
      engine->SetLegacy(nullptr);
   }
}

} // namespace TeensyFX

using namespace TeensyFX;

MSGPI_EXPORT void MSGPIAPI TeensyFXPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api)
{
   msgApi = api;
   endpointId = sessionId;
   LPISetup(endpointId, msgApi);
   teensyfx::SetLogSink([](teensyfx::LogLevel level, const std::string& msg)
      {
         switch (level)
         {
         case teensyfx::LogLevel::Error: LOGE(msg); break;
         case teensyfx::LogLevel::Warn: LOGW(msg); break;
         default: LOGI(msg); break;
         }
      });

   engine = std::make_unique<teensyfx::Engine>();
   engine->SetNotifier(Notify);
   for (MsgSettingDef* prop : allProps)
      msgApi->RegisterSetting(endpointId, prop);

   const unsigned int getVpxApiId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_MSG_GET_API);
   msgApi->BroadcastMsg(endpointId, getVpxApiId, &vpxApi);
   msgApi->ReleaseMsgID(getVpxApiId);

   controllers = std::make_unique<PinballPlugin::Controller::CtrlItemConsumer<ControllerDef>>(
      msgApi, endpointId, CTLPI_CONTROLLERS_GET_MSG, CTLPI_CONTROLLERS_ON_CHG_MSG,
      [](std::vector<ControllerDef>& items)
      {
         // Prefer a PinMAME controller (solenoid/lamp/GI events), otherwise keep the first one (B2S 'E' events)
         const ControllerDef* selected = nullptr;
         for (const ControllerDef& c : items)
         {
            if (PinballPlugin::Controller::CtrlGetGameNamespace(c.gameId) == "pinmame")
            {
               selected = &c;
               break;
            }
            if (selected == nullptr)
               selected = &c;
         }
         if (selected == nullptr)
         {
            items.clear();
            return;
         }
         const ControllerDef keep = *selected;
         items.clear();
         items.push_back(keep);
      },
      []() { eventStream = nullptr; }, []() { SetupEvents(); });
   controllers->Subscribe();

   msgApi->SubscribeMsg(endpointId, onGameStartId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_START), OnGameStart, nullptr);
   msgApi->SubscribeMsg(endpointId, onGameEndId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_END), OnGameEnd, nullptr);
   LOGI("TeensyFX loaded");
}

MSGPI_EXPORT void MSGPIAPI TeensyFXPluginUnload()
{
   msgApi->UnsubscribeMsg(onGameStartId, OnGameStart, nullptr);
   msgApi->UnsubscribeMsg(onGameEndId, OnGameEnd, nullptr);
   msgApi->ReleaseMsgID(onGameStartId);
   msgApi->ReleaseMsgID(onGameEndId);
   eventStream = nullptr;
   ++legacyGeneration;
   WaitLegacyLoader();
   if (engine)
      engine->Stop();
   controllers->Unsubscribe();
   controllers = nullptr;
   msgApi->FlushPendingCallbacks(endpointId);
   teensyfx::SetLogSink(nullptr);
   engine = nullptr;
   gameRunning = false;
   msgApi = nullptr;
   vpxApi = nullptr;
}
