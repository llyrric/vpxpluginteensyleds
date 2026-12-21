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

#include "teensyfx/AutoPalette.h"
#include "teensyfx/DofLoader.h"
#include "teensyfx/Engine.h"
#include "teensyfx/Fallback.h"
#include "teensyfx/Json.h"
#include "teensyfx/LedFx.h"
#include "teensyfx/PackUpdater.h"
#include "teensyfx/Log.h"
#include "teensyfx/TableMap.h"
#include "teensyfx/VpxTable.h"
#include "teensyfx/Util.h"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#else
#include <dlfcn.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <tuple>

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
static std::thread tableMapLoader;
static std::atomic<int> tableMapGeneration { 0 };
static std::thread packUpdater;
static std::atomic<bool> packUpdaterStop { false };
static bool downloadPacks = true;
static bool frontendAttract = true;     // front end: attract mode of the selected table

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
static int GetFallbackMode() { return Live().fallbackMode; }
static void SetFallbackMode(int v) { Live().fallbackMode = v; }
static int GetAutoColors() { return Live().autoColors ? 1 : 0; }
static void SetAutoColors(int v) { Live().autoColors = v != 0; }
static int GetDownloadPacks() { return downloadPacks ? 1 : 0; }
static void SetDownloadPacks(int v) { downloadPacks = v != 0; }
static int GetFrontendAttract() { return frontendAttract ? 1 : 0; }
static bool frontendSession = false;    // VPX runs its front end (no table)
static void StartFrontendWatcher();
static void StopFrontendWatcher();
static void SetFrontendAttract(int v)
{
   const bool on = v != 0;
   if (on == frontendAttract)
      return;
   frontendAttract = on;
   // takes effect right away in the front end
   if (frontendSession && engine)
   {
      if (on)
         StartFrontendWatcher();
      else
      {
         StopFrontendWatcher();
         engine->SetPack(nullptr);
         LOGI("Front end attract mode: off");
      }
   }
}
static float GetEffectsMix() { return Live().effectsMix; }
static void SetEffectsMix(float v) { Live().effectsMix = v; }
static int GetFps() { return Live().fps; }
static void SetFps(int v) { Live().fps = v; }
static int GetTestPattern() { return Live().testPattern; }
static void SetTestPattern(int v) { Live().testPattern = v; }

// Which effects a table uses: the old DOF effects (its DOF config line) or its TeensyFX file (a .ledfx.json pack;
// tables without one keep the DOF effects). Global setting, with a per-table choice saved in table-settings.json
// next to the plugin.
static int effectsSystem = 1;          // 0 = old DOF effects, 1 = TeensyFX files
static int tableChoice = 0;            // this table: 0 = the global setting, 1 = old DOF effects, 2 = TeensyFX file
static std::string tableKey;           // the running table's file name
static std::chrono::steady_clock::time_point gameStartTime;
struct TableInfo;
static void SelectPack(const TableInfo* frontendTable = nullptr);
static std::thread frontendWatcher;
static std::atomic<bool> frontendStop { false };
static std::atomic<bool> inFrontend { false };
static void SaveTableChoice();
static int GetEffectsSystem() { return effectsSystem; }
static void SetEffectsSystem(int v)
{
   if (v == effectsSystem)
      return;
   effectsSystem = v;
   if (gameRunning && engine)
      SelectPack();
}
static int GetTableChoice() { return gameRunning ? tableChoice : 0; }
static void SetTableChoice(int v)
{
   // Only a change made in the F12 menu during a game counts: a value VPX applies while loading the plugin or the
   // table (the last table's choice, saved globally) must not overwrite this table's choice
   if (!gameRunning || tableKey.empty() || v == tableChoice || std::chrono::steady_clock::now() - gameStartTime < std::chrono::seconds(3))
      return;
   tableChoice = v;
   SaveTableChoice();
   if (engine)
      SelectPack();
}

static const char* testPatternNames[] = { "Off", "Zone colors", "Chase (orientation)", "Red / green / blue", "White", "Teensy outputs (pins)", "Blocks of 64 LEDs (panels)", "One zone at a time" };
static const char* effectsSystemNames[] = { "Old DOF effects", "TeensyFX files (DOF when a table has none)" };
static const char* tableChoiceNames[] = { "Use the global setting", "Old DOF effects", "TeensyFX file" };
static const char* fallbackModeNames[] = { "Off", "Tables without a pack or DOF effects", "Tables without a pack", "Always" };

MSGPI_FLOAT_SETTING(brightnessProp, "Brightness", "Brightness", "Overall LED brightness", true, 0.f, 1.f, 0.05f, 1.f, GetBrightness, SetBrightness);
MSGPI_FLOAT_SETTING(gammaProp, "Gamma", "Gamma", "Output gamma: 1 = linear like DOF, higher makes dim colors darker", true, 1.f, 3.f, 0.1f, 1.f, GetGamma, SetGamma);
MSGPI_FLOAT_SETTING(legacyMixProp, "LegacyMix", "Legacy DOF effects", "Strength of the table's DOF config effects (layer 0)", true, 0.f, 1.f, 0.05f, 1.f, GetLegacyMix, SetLegacyMix);
MSGPI_ENUM_SETTING(effectsSystemProp, "EffectsSystem", "Effects", "All tables: the old DOF effects (DOF config tool), or the table's TeensyFX file (made with teensyfx-cli convert, or a community pack) when it has one", true, 0, 2, effectsSystemNames, 1, GetEffectsSystem, SetEffectsSystem);
MSGPI_ENUM_SETTING(tableChoiceProp, "ThisTable", "Effects for this table", "Overrides the Effects setting for the running table (saved in table-settings.json next to the plugin)", true, 0, 3, tableChoiceNames, 0, GetTableChoice, SetTableChoice);
MSGPI_ENUM_SETTING(fallbackModeProp, "GenericEffects", "Generic effects", "When the generic effects (layer 1: solenoid bursts, switch sparks, attract mode) run", true, 0, 4, fallbackModeNames, 1, GetFallbackMode, SetFallbackMode);
MSGPI_BOOL_SETTING(autoColorsProp, "AutoColors", "Colors from the table art", "Effect colors picked from the backglass and playfield art, with live accent colors from a colorized DMD (packs can keep their own)", true, true, GetAutoColors, SetAutoColors);
MSGPI_BOOL_SETTING(frontendAttractProp, "FrontendAttract", "Front end attract mode", "On: while the VPX front end shows a table, the LEDs play the attract mode of its TeensyFX file (a few seconds after you stop on a table). Off: the LEDs stay dark in the front end", true, true, GetFrontendAttract, SetFrontendAttract);
MSGPI_BOOL_SETTING(downloadPacksProp, "DownloadPacks", "Download community packs", "Once a day when VPX starts, download new and updated effect packs from the TeensyFX repository", true, true, GetDownloadPacks, SetDownloadPacks);
MSGPI_FLOAT_SETTING(fallbackMixProp, "FallbackMix", "Generic effects strength", "Strength of the generic effects (layer 1)", true, 0.f, 1.f, 0.05f, 1.f, GetFallbackMix, SetFallbackMix);
MSGPI_FLOAT_SETTING(effectsMixProp, "EffectsMix", "Pack effects", "Strength of the table's .ledfx pack effects (layer 2)", true, 0.f, 2.f, 0.05f, 1.f, GetEffectsMix, SetEffectsMix);
MSGPI_INT_SETTING(fpsProp, "FPS", "Frame rate", "LED updates per second", true, 30, 120, 60, GetFps, SetFps);
MSGPI_ENUM_SETTING(testPatternProp, "TestPattern", "Test pattern", "Hardware test patterns (replace all effects while active)", true, 0, 8, testPatternNames, 0, GetTestPattern, SetTestPattern);
MSGPI_STRING_VAL_SETTING(portProp, "ComPort", "COM port", "Teensy serial port, empty = use cabinet_layout.json", true, "", 64);

static MsgSettingDef* const allProps[] = { &effectsSystemProp, &tableChoiceProp, &brightnessProp, &gammaProp, &legacyMixProp, &fallbackModeProp, &autoColorsProp, &frontendAttractProp, &downloadPacksProp, &fallbackMixProp, &effectsMixProp, &fpsProp, &testPatternProp, &portProp };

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

static void SelectLegacy(std::shared_ptr<const teensyfx::LedFxPack> pack)
{
   WaitLegacyLoader();
   const bool fileEffects = pack && !pack->areaEffects.empty();
   if (currentLayout.dof.Empty() && !fileEffects)
   {
      LOGI("DOF layer: no \"dof\" section in cabinet_layout.json, DOF table effects are off");
      engine->SetLegacy(nullptr);
      return;
   }
   const int gen = ++legacyGeneration;
   legacyLoader = std::thread([gen, layout = currentLayout, rom = currentRom, table = GetTable().name, pack]()
      {
         const auto start = std::chrono::steady_clock::now();
         teensyfx::dof::LegacyResult r = dofCache.Build(layout.dof, layout, rom, table, pack.get());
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

// Event positions: reads the table file on a worker thread (elements and script), then hands the map to the engine
static void WaitTableMapLoader()
{
   if (tableMapLoader.joinable())
      tableMapLoader.join();
}

static void LoadTableMap()
{
   WaitTableMapLoader();
   engine->SetTableMap(nullptr);
   engine->SetAutoPalette(nullptr);
   const std::string path = GetTable().path;
   if (path.empty())
      return;
   const int gen = ++tableMapGeneration;
   tableMapLoader = std::thread([gen, path]()
      {
         const auto start = std::chrono::steady_clock::now();
         teensyfx::VpxTable table;
         std::string error;
         if (!table.Load(teensyfx::PathFromUtf8(path), error, true))
         {
            LOGW("Table positions: "s + error);
            return;
         }
         auto map = std::make_shared<teensyfx::TableMap>();
         map->Build(table);
         // colors from the table art (backglass beside the table, playfield image)
         auto palette = std::make_shared<teensyfx::Palette>();
         std::string paletteSummary;
         const bool havePalette = teensyfx::TablePalette(teensyfx::PathFromUtf8(path), table, *palette, paletteSummary);
         const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
         if (gen != tableMapGeneration || !engine)
            return;
         int w = 0, s = 0, l = 0, e = 0;
         for (const auto& [key, p] : map->Points())
            switch (teensyfx::EventKeyType(key))
            {
            case 'W': w++; break;
            case 'S': s++; break;
            case 'L': l++; break;
            case 'E': e++; break;
            default: break;
            }
         LOGI("Table positions: "s + std::to_string(w) + " switches, " + std::to_string(s) + " solenoids, " + std::to_string(l) + " lamps, " + std::to_string(e)
            + " DOF events placed (" + std::to_string(table.items.size()) + " table elements, read in " + std::to_string(ms) + " ms)");
         engine->SetTableMap(map);
         LOGI("Table colors: "s + (havePalette ? "" : "none, default colors kept - ") + paletteSummary);
         engine->SetAutoPalette(havePalette ? palette : nullptr);
      });
}

// table-settings.json next to the plugin: { "tables": { "<table file name>": "dof" | "teensyfx" } }
static std::filesystem::path TableSettingsFile() { return PluginFolder() / "table-settings.json"; }

static void LoadTableChoice()
{
   tableChoice = 0;
   teensyfx::JsonValue root;
   teensyfx::JsonError err;
   std::error_code ec;
   if (tableKey.empty() || !std::filesystem::exists(TableSettingsFile(), ec))
      return;
   if (!teensyfx::ParseJsonFile(teensyfx::PathToUtf8(TableSettingsFile()), root, err))
   {
      LOGW("table-settings.json: "s + err.ToString());
      return;
   }
   for (const auto& [name, value] : root["tables"].Members())
      if (teensyfx::IEquals(name, tableKey))
         tableChoice = teensyfx::IEquals(value.AsString(""), "dof") ? 1 : teensyfx::IEquals(value.AsString(""), "teensyfx") ? 2 : 0;
}

static void SaveTableChoice()
{
   teensyfx::JsonValue root;
   teensyfx::JsonError err;
   std::error_code ec;
   if (std::filesystem::exists(TableSettingsFile(), ec) && !teensyfx::ParseJsonFile(teensyfx::PathToUtf8(TableSettingsFile()), root, err))
   {
      LOGW("table-settings.json can't be read, not changed: "s + err.ToString());
      return;
   }
   teensyfx::JsonValue tables = teensyfx::JsonValue::MakeObject();
   for (const auto& [name, value] : root["tables"].Members())
      if (!teensyfx::IEquals(name, tableKey))
         tables.Set(name, value);
   if (tableChoice != 0)
      tables.Set(tableKey, teensyfx::JsonValue::MakeString(tableChoice == 1 ? "dof" : "teensyfx"));
   teensyfx::JsonValue out = teensyfx::JsonValue::MakeObject();
   out.Set("tables", std::move(tables));
   std::ofstream file(TableSettingsFile(), std::ios::binary);
   file << teensyfx::WriteJson(out, 2);
   LOGI("Effects for table '"s + tableKey + "': " + tableChoiceNames[std::clamp(tableChoice, 0, 2)] + (file ? " (saved in table-settings.json)" : " (table-settings.json can't be written)"));
}

// The table's effects: its TeensyFX file (a pack) when the Effects setting says so and it has one, else its DOF config
static void SelectPack(const TableInfo* frontendTable)
{
   const TableInfo table = frontendTable ? *frontendTable : GetTable();
   const bool useFiles = tableChoice == 1 ? false : tableChoice == 2 ? true : effectsSystem == 1;
   const std::string why = tableChoice != 0 ? "setting for this table" : "Effects setting";
   std::shared_ptr<const teensyfx::LedFxPack> pack;
   if (useFiles)
   {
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
               LOGW("TeensyFX file "s + teensyfx::PathToUtf8(beside) + " not loaded: " + report.error);
            for (const std::string& w : report.warnings)
               LOGW("TeensyFX file "s + teensyfx::PathToUtf8(beside) + ": " + w);
         }
      }
      // 2. The shared packs folder (packs_folder in cabinet_layout.json), the plugin packs folder, then the downloaded
      //    community packs, matched by rom, else by the table's DOF config name (tablemappings.xml) or file name
      if (!pack)
      {
         const std::string configName = currentRom.empty() ? dofCache.ConfigName(currentLayout.dof, "", table.name) : currentRom;
         // the shared packs folder of the layout (both VPX installs), the plugin's own packs, then the downloads
         std::vector<std::filesystem::path> folders;
         if (!currentLayout.packsFolder.empty())
            folders.push_back(PluginFolder() / teensyfx::PathFromUtf8(currentLayout.packsFolder)); // an absolute path replaces the plugin folder
         folders.push_back(PluginFolder() / "packs");
         folders.push_back(PluginFolder() / "cache");
         for (const auto& folder : folders)
         {
            teensyfx::PackLibrary lib;
            lib.ScanFolder(teensyfx::PathToUtf8(folder));
            pack = lib.FindBest(configName, table.name, "");
            if (pack)
               break;
         }
      }
      if (pack)
         LOGI("Effects: TeensyFX file '"s + pack->name + "' (" + pack->sourcePath + ") - " + why + ": TeensyFX files");
      else
         LOGI("Effects: old DOF effects - no TeensyFX file for rom '"s + currentRom + "' / table '" + table.name + "'");
   }
   else
      LOGI("Effects: old DOF effects - "s + why + ": old DOF effects");
   if (frontendTable)
   {
      // Front end: only the file's attract mode ("idle" effects), starting right away instead of after the quiet time
      std::shared_ptr<teensyfx::LedFxPack> attract;
      if (pack)
      {
         attract = std::make_shared<teensyfx::LedFxPack>(*pack);
         attract->effects.clear();
         attract->areaEffects.clear();
         attract->legacy.enabled = false;
         for (const teensyfx::EffectSpec& e : pack->effects)
            if (e.trigger.mode == teensyfx::TriggerSpec::Mode::Idle)
            {
               attract->effects.push_back(e);
               attract->effects.back().trigger.idleMs = 800;
            }
         if (attract->effects.empty())
            attract = nullptr;
      }
      LOGI("Front end: '"s + table.name + "' - " + (attract ? "attract mode of '" + pack->name + "' (" + std::to_string(attract->effects.size()) + " effects)" : "no attract mode in a TeensyFX file"));
      engine->SetPack(attract);
      engine->SetLegacy(nullptr);
      return;
   }
   engine->SetPack(pack);
   SelectLegacy(pack);
}

///////////////////////////////////////////////////////////////////////////////
// Game events

static std::unique_ptr<PinballPlugin::Controller::CtrlItemConsumer<ControllerDef>> controllers;
static std::unique_ptr<B2SPluginEventStream> eventStream;

///////////////////////////////////////////////////////////////////////////////
// Display (DMD) frames: analyzed on the render thread for reactions and live colors

static std::unique_ptr<PinballPlugin::Controller::CtrlItemConsumer<DisplaySrcId>> displays;
static uint64_t loggedDisplay = 0; // render thread

// The display to analyze: one no other source replaces (a Serum / VNI colorization replaces the PinMAME DMD),
// in color if possible, else the largest
static const DisplaySrcId* PickDisplay(const std::vector<DisplaySrcId>& items)
{
   const DisplaySrcId* best = nullptr;
   auto rank = [](const DisplaySrcId& d) {
      const bool color = d.frameFormat == CTLPI_DISPLAY_FORMAT_SRGB888 || d.frameFormat == CTLPI_DISPLAY_FORMAT_SRGB565;
      return std::make_tuple(color ? 1 : 0, d.overrideId.id != 0 ? 1 : 0, static_cast<uint64_t>(d.width) * d.height);
   };
   for (const DisplaySrcId& d : items)
   {
      if (d.GetRenderFrame == nullptr || d.width < 16 || d.height < 4)
         continue;
      if (d.frameFormat != CTLPI_DISPLAY_FORMAT_LUM32F && d.frameFormat != CTLPI_DISPLAY_FORMAT_SRGB888 && d.frameFormat != CTLPI_DISPLAY_FORMAT_SRGB565)
         continue;
      bool replaced = false;
      for (const DisplaySrcId& o : items)
         if (&o != &d && o.overrideId.id != 0 && o.overrideId.id == d.id.id)
            replaced = true;
      if (replaced)
         continue;
      if (best == nullptr || rank(d) > rank(*best))
         best = &d;
   }
   return best;
}

static void FeedDisplay(teensyfx::DmdAnalyzer& analyzer, double now)
{
   if (!displays)
      return;
   displays->With([&](const std::vector<DisplaySrcId>& items)
      {
         const DisplaySrcId* d = PickDisplay(items);
         if (d == nullptr)
            return;
         const DisplayFrame frame = d->GetRenderFrame(d->callContext);
         if (frame.frame == nullptr)
            return;
         teensyfx::DmdFrameView view;
         view.width = d->width;
         view.height = d->height;
         view.format = d->frameFormat == CTLPI_DISPLAY_FORMAT_LUM32F ? teensyfx::DmdFormat::Lum32F
            : d->frameFormat == CTLPI_DISPLAY_FORMAT_SRGB888        ? teensyfx::DmdFormat::Srgb888
                                                                    : teensyfx::DmdFormat::Srgb565;
         view.data = frame.frame;
         view.frameId = frame.frameId;
         view.sourceId = d->id.id;
         view.colorizer = d->overrideId.id != 0;
         if (loggedDisplay != d->id.id)
         {
            loggedDisplay = d->id.id;
            LOGI("DMD: reading display "s + std::to_string(d->width) + "x" + std::to_string(d->height) + " "
               + (view.format == teensyfx::DmdFormat::Lum32F ? "monochrome" : "color") + (view.colorizer ? ", colorized (replaces another display)" : "")
               + " (" + std::to_string(items.size()) + " display source(s))");
         }
         analyzer.Feed(view, now);
      });
}

///////////////////////////////////////////////////////////////////////////////
// SPIKE 2 tables: the SPIKE 2 VPX app plays them in VPX with its own COM controller (Spike2Vpx.Controller),
// which is not a VPX plugin controller, so no switch or coil events reach the plugin bus. The controller
// writes every switch and coil change to its log as it happens:
//   "19:50:30 sw 1074 -> id 74 = 1"   -> W1074 = 1 (the table's 1000+ switch numbers)
//   "19:50:29 sol 46 -> 0"            -> S46 = 0
// so while a table runs, a thread reads the new lines of that log.

static std::thread spike2Reader;
static std::atomic<bool> spike2Stop { false };
static std::atomic<int> spike2Events { 0 };

static void StopSpike2Reader()
{
   spike2Stop = true;
   if (spike2Reader.joinable())
      spike2Reader.join();
   const int n = spike2Events.exchange(0);
   if (n > 0)
   {
      const std::string text = "SPIKE 2: "s + std::to_string(n) + " switch / coil events read from the SPIKE 2 controller log";
      LOGI(text);
      // Also in a file: the VPX that plays SPIKE 2 games starts while the front end VPX still holds vpinball.log
      std::ofstream status(PluginFolder() / "spike2-last-game.txt", std::ios::trunc);
      status << text << " (table: " << GetTable().name << ")\n";
   }
}

// One log line -> event; false if it is not a switch or coil change
static bool ParseSpike2Line(const std::string& line, char& type, int& index, int& value)
{
   // "HH:MM:SS " then "sw N -> id I = V" or "sol N -> V"
   if (line.size() < 12 || line[2] != ':' || line[5] != ':' || line[8] != ' ')
      return false;
   const char* p = line.c_str() + 9;
   int n = 0, v = 0, id = 0;
   if (std::sscanf(p, "sw %d -> id %d = %d", &n, &id, &v) == 3)
      type = 'W';
   else if (std::sscanf(p, "sol %d -> %d", &n, &v) == 2 && std::strncmp(p, "sol ", 4) == 0)
      type = 'S';
   else
      return false;
   index = n;
   value = v;
   return true;
}

static void StartSpike2Reader()
{
#ifdef _WIN32
   if (spike2Reader.joinable())
      return;
   PWSTR localAppData = nullptr;
   std::filesystem::path log;
   if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)))
      log = std::filesystem::path(localAppData) / "Spike2Vpx" / "logs" / "play" / "controller.log";
   CoTaskMemFree(localAppData);
   std::error_code ec;
   if (log.empty() || !std::filesystem::exists(log, ec))
      return;
   spike2Stop = false;
   spike2Events = 0;
   spike2Reader = std::thread([log]()
      {
         // Start at the end: only lines written during this game count
         std::error_code ec;
         uint64_t offset = std::filesystem::file_size(log, ec);
         std::string pending;
         bool announced = false;
         std::vector<char> buffer(64 * 1024);
         while (!spike2Stop)
         {
            // Opened for each read, sharing everything, so SPIKE 2 can still write, rename or delete its log
            HANDLE file = CreateFileW(log.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE)
            {
               LARGE_INTEGER size {};
               GetFileSizeEx(file, &size);
               if (static_cast<uint64_t>(size.QuadPart) < offset)
               {
                  offset = 0; // a new log (SPIKE 2 started over)
                  pending.clear();
               }
               LARGE_INTEGER pos {};
               pos.QuadPart = static_cast<LONGLONG>(offset);
               SetFilePointerEx(file, pos, nullptr, FILE_BEGIN);
               DWORD read = 0;
               while (!spike2Stop && ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) && read > 0)
               {
                  offset += read;
                  pending.append(buffer.data(), read);
               }
               CloseHandle(file);
               size_t start = 0, end;
               while ((end = pending.find('\n', start)) != std::string::npos)
               {
                  std::string line = pending.substr(start, end - start);
                  start = end + 1;
                  if (!line.empty() && line.back() == '\r')
                     line.pop_back();
                  char type;
                  int index, value;
                  if (ParseSpike2Line(line, type, index, value))
                  {
                     if (!announced)
                     {
                        announced = true;
                        LOGI("SPIKE 2: switch and coil events from the SPIKE 2 controller log ("s + teensyfx::PathToUtf8(log) + ")");
                     }
                     ++spike2Events;
                     if (engine)
                        engine->Events().Push(type, index, value);
                  }
               }
               pending.erase(0, start);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
         }
      });
#endif
}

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
   // Maybe a SPIKE 2 table: its events are only in the SPIKE 2 log. Started even when there is a plugin
   // controller (SPIKE 2 games still load controller.vbs, so the PinMAME plugin registers one that stays silent);
   // the log only grows during a SPIKE 2 game, so other tables get nothing from it.
   if (!GetTable().path.empty())
      StartSpike2Reader();
}

///////////////////////////////////////////////////////////////////////////////
// Front end: VPX 10.9 has no plugin event for the table selected in its front end, but it saves the selection
// as [Frontend] LastTable in VPinballX.ini a few seconds after it changes; a thread watches that file.

static std::filesystem::path VpxIniPath()
{
#ifdef _WIN32
   PWSTR appData = nullptr;
   std::filesystem::path base;
   if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)))
      base = std::filesystem::path(appData) / "VPinballX";
   CoTaskMemFree(appData);
   if (base.empty())
      return {};
   std::error_code ec;
   if (std::filesystem::exists(base / "10.9" / "VPinballX.ini", ec))
      return base / "10.9" / "VPinballX.ini";
   // another version folder: the most recently written settings file
   std::filesystem::path best;
   std::filesystem::file_time_type bestTime {};
   for (const auto& entry : std::filesystem::directory_iterator(base, ec))
   {
      const auto ini = entry.path() / "VPinballX.ini";
      const auto t = std::filesystem::last_write_time(ini, ec);
      if (!ec && (best.empty() || t > bestTime))
      {
         best = ini;
         bestTime = t;
      }
   }
   return best;
#else
   const char* home = std::getenv("HOME");
   return home ? std::filesystem::path(home) / ".local" / "share" / "VPinballX" / "10.9" / "VPinballX.ini" : std::filesystem::path();
#endif
}

// [Frontend] LastTable of the settings file, empty if none
static std::string ReadLastTable(const std::filesystem::path& ini)
{
   std::ifstream file(ini, std::ios::binary);
   std::string line;
   bool section = false;
   while (std::getline(file, line))
   {
      line = teensyfx::Trim(line);
      if (!line.empty() && line[0] == '[')
         section = teensyfx::IEquals(line, "[Frontend]");
      else if (section && line.size() > 9 && teensyfx::IEquals(line.substr(0, 9), "LastTable"))
      {
         const size_t eq = line.find('=');
         if (eq != std::string::npos && teensyfx::IEquals(teensyfx::Trim(line.substr(0, eq)), "LastTable"))
            return teensyfx::Trim(line.substr(eq + 1));
      }
   }
   return {};
}

static void StopFrontendWatcher()
{
   frontendStop = true;
   if (frontendWatcher.joinable())
      frontendWatcher.join();
   inFrontend = false;
}

static void StartFrontendWatcher()
{
   StopFrontendWatcher();
   const auto ini = VpxIniPath();
   if (ini.empty())
   {
      LOGW("Front end: VPinballX.ini not found, no attract mode in the front end");
      return;
   }
   frontendStop = false;
   inFrontend = true;
   LOGI("Front end: watching the selected table ([Frontend] LastTable in "s + teensyfx::PathToUtf8(ini) + ")");
   frontendWatcher = std::thread([ini]()
      {
         std::filesystem::file_time_type seen {};
         std::string current;
         bool first = true;
         while (!frontendStop)
         {
            std::error_code ec;
            const auto t = std::filesystem::last_write_time(ini, ec);
            if (!ec && (first || t != seen))
            {
               seen = t;
               first = false;
               const std::string path = ReadLastTable(ini);
               if (!path.empty() && path != current)
               {
                  current = path;
                  TableInfo table;
                  table.path = path;
                  table.name = teensyfx::PathToUtf8(teensyfx::PathFromUtf8(path).stem());
                  SelectPack(&table);
               }
            }
            for (int i = 0; i < 5 && !frontendStop; i++)
               std::this_thread::sleep_for(std::chrono::milliseconds(100));
         }
      });
}

static void MSGPIAPI OnGameStart(const unsigned int, void*, void*)
{
   gameRunning = true;
   gameStartTime = std::chrono::steady_clock::now();
   tableKey = GetTable().name;
   LoadTableChoice();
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
   {
      // Layer 1: fallback.ledfx.json next to the plugin, else the built-in generic effects
      auto fallback = std::make_shared<teensyfx::LedFxPack>();
      teensyfx::ParseReport report;
      if (teensyfx::LoadFallbackPack(teensyfx::PathToUtf8(PluginFolder() / "fallback.ledfx.json"), *fallback, report))
         engine->SetFallback(fallback);
      else
         LOGE("Generic effects not loaded: "s + report.error);
      for (const std::string& w : report.warnings)
         LOGW("Generic effects: "s + w);
   }
   currentLayout = layout;
   engine->Start(layout, port);
   LoadTableMap();
   SelectPack();
   SetupEvents();
   frontendSession = GetTable().path.empty();
   if (frontendSession && frontendAttract)
      StartFrontendWatcher(); // no table: the VPX front end
}

static void MSGPIAPI OnGameEnd(const unsigned int, void*, void*)
{
   gameRunning = false;
   frontendSession = false;
   StopFrontendWatcher();
   StopSpike2Reader();
   eventStream = nullptr;
   ++legacyGeneration;
   ++tableMapGeneration;
   WaitLegacyLoader();
   WaitTableMapLoader();
   if (engine)
   {
      engine->Stop(); // clears the LEDs
      const teensyfx::DmdStats dmd = engine->DmdStatistics();
      if (dmd.frames > 0)
         LOGI("DMD: "s + std::to_string(dmd.width) + "x" + std::to_string(dmd.height) + " " + dmd.format + ", " + std::to_string(dmd.frames) + " frames, "
            + std::to_string(dmd.scenes) + " scene changes, " + std::to_string(dmd.flashes) + " flashes, colors " + (dmd.colorized ? "used" : "none (monochrome)"));
      else
         LOGI("DMD: no display frames seen");
      loggedDisplay = 0;
      engine->SetPack(nullptr);
      engine->SetLegacy(nullptr);
      engine->SetTableMap(nullptr);
      engine->SetAutoPalette(nullptr);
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

   // Frames are only read inside With() on the render thread, so nothing to release when the list changes
   displays = std::make_unique<PinballPlugin::Controller::CtrlItemConsumer<DisplaySrcId>>(
      msgApi, endpointId, CTLPI_DISPLAY_GET_SRC_MSG, CTLPI_DISPLAY_ON_SRC_CHG_MSG, nullptr, nullptr, nullptr);
   displays->Subscribe();
   engine->SetDmdProvider(FeedDisplay);

   msgApi->SubscribeMsg(endpointId, onGameStartId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_START), OnGameStart, nullptr);
   msgApi->SubscribeMsg(endpointId, onGameEndId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_END), OnGameEnd, nullptr);
   // Community packs: checked in the background, used from the next table on
   packUpdaterStop = false;
   if (downloadPacks)
      packUpdater = std::thread([]()
         {
            teensyfx::PackUpdateOptions o;
            o.cacheDir = PluginFolder() / "cache";
            o.cancel = &packUpdaterStop;
            const teensyfx::PackUpdateResult r = teensyfx::UpdatePacks(o);
            if (r.skipped)
               return;
            for (const std::string& m : r.messages)
               LOGI("Community packs: "s + m);
            if (r.ok)
               LOGI("Community packs: "s + r.Summary());
            else
               LOGW("Community packs: "s + r.Summary());
         });
   LOGI("TeensyFX loaded");
}

MSGPI_EXPORT void MSGPIAPI TeensyFXPluginUnload()
{
   StopFrontendWatcher();
   packUpdaterStop = true; // do not keep VPX waiting for the community pack downloads
   if (packUpdater.joinable())
      packUpdater.join();
   msgApi->UnsubscribeMsg(onGameStartId, OnGameStart, nullptr);
   msgApi->UnsubscribeMsg(onGameEndId, OnGameEnd, nullptr);
   msgApi->ReleaseMsgID(onGameStartId);
   msgApi->ReleaseMsgID(onGameEndId);
   StopSpike2Reader();
   eventStream = nullptr;
   ++legacyGeneration;
   ++tableMapGeneration;
   WaitLegacyLoader();
   WaitTableMapLoader();
   if (engine)
   {
      engine->Stop();
      engine->SetDmdProvider(nullptr);
   }
   controllers->Unsubscribe();
   controllers = nullptr;
   displays->Unsubscribe();
   displays = nullptr;
   msgApi->FlushPendingCallbacks(endpointId);
   teensyfx::SetLogSink(nullptr);
   engine = nullptr;
   gameRunning = false;
   msgApi = nullptr;
   vpxApi = nullptr;
}
