// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - engine: owns the Teensy driver, the compositor and the render thread.
#pragma once

#include "teensyfx/Compositor.h"
#include "teensyfx/Dmd.h"
#include "teensyfx/Events.h"
#include "teensyfx/Fallback.h"
#include "teensyfx/Layout.h"
#include "teensyfx/LedFx.h"
#include "teensyfx/TeensyDriver.h"
#include "teensyfx/TableMap.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace teensyfx {

// Live tunables (written by the host at any time, read by the render thread)
struct EngineSettings
{
   std::atomic<float> brightness { 1.f };
   std::atomic<float> gamma { 1.0f };      // 1.0 = linear, like DOF's Linear curves
   std::atomic<float> legacyMix { 1.f };
   std::atomic<float> fallbackMix { 1.f };
   std::atomic<int> fallbackMode { 1 };    // FallbackMode: when layer 1 runs
   std::atomic<bool> autoColors { true };  // palette from the table art (SetAutoPalette) and live colorized DMD colors
   std::atomic<float> effectsMix { 1.f };
   std::atomic<int> fps { 60 };
   std::atomic<int> testPattern { 0 };     // TestPatternLayer::Pattern
};

struct EngineStatus
{
   bool connected = false;
   std::string port;
   std::string message;
   double fps = 0.0;
   double frameMs = 0.0;
   uint64_t frames = 0;
};

class Engine
{
public:
   using Notifier = std::function<void(const std::string&)>;

   Engine();
   ~Engine();

   // Connects to the controller (if dryRun is false) and starts the render thread
   bool Start(const CabinetLayout& layout, const std::string& portOverride, bool dryRun = false);
   void Stop();
   [[nodiscard]] bool IsRunning() const { return m_running; }

   // Installs (or removes with nullptr) the table pack. Thread safe, applied on the next frame.
   void SetPack(std::shared_ptr<const LedFxPack> pack);
   // Layer 1: the generic effects pack (nullptr = none)
   void SetFallback(std::shared_ptr<const LedFxPack> pack);
   // Layer 0: the DOF effects of the current table (nullptr = none). Built by the caller, run on the render thread.
   void SetLegacy(std::shared_ptr<dof::Runtime> runtime);
   // Where table events happen on the playfield (nullptr = unknown): event effects start there
   void SetTableMap(std::shared_ptr<const TableMap> map);
   // Colors picked from the table art (nullptr = none): under the packs' own colors, used while autoColors is on
   void SetAutoPalette(std::shared_ptr<const Palette> palette);
   EventBus& Events() { return m_events; }
   EngineSettings& Settings() { return m_settings; }
   [[nodiscard]] EngineStatus Status() const;
   // Called from the render thread on connection changes (keep it short, marshal to your UI thread)
   void SetNotifier(Notifier notifier) { m_notifier = std::move(notifier); }
   // Optional audio energy provider (0..1), polled each frame
   void SetAudioLevelProvider(std::function<float()> provider);
   // Optional display provider, called each frame on the render thread: it feeds the current frame of the
   // display to analyze (if any) to the analyzer (DmdAnalyzer::Feed)
   using DmdProvider = std::function<void(DmdAnalyzer& analyzer, double now)>;
   void SetDmdProvider(DmdProvider provider);
   // DMD statistics of the last game (read after Stop)
   [[nodiscard]] DmdStats DmdStatistics() const;
   // Dry run inspection: last composited canvas (copied)
   [[nodiscard]] std::vector<Color> SnapshotCanvas() const;

private:
   void Run();
   void ApplyPack(const RenderContext& ctx);
   bool TryConnect();

   CabinetLayout m_layout;
   std::string m_port;
   bool m_dryRun = false;
   TeensyDriver m_driver;
   ZoneMapper m_mapper;
   Compositor m_compositor;
   EffectLayer* m_effectsLayer = nullptr;
   EffectLayer* m_fallbackLayer = nullptr;
   LegacyDofLayer* m_legacyLayer = nullptr;
   TestPatternLayer* m_testLayer = nullptr;
   GameState m_state;
   Palette m_palette;
   EventBus m_events;
   EngineSettings m_settings;
   Notifier m_notifier;

   std::mutex m_packMutex;
   std::shared_ptr<const LedFxPack> m_pendingPack;
   std::shared_ptr<const LedFxPack> m_fallbackPack;
   std::shared_ptr<const LedFxPack> m_loadedFallback; // render thread
   bool m_packChanged = false;
   std::shared_ptr<dof::Runtime> m_pendingLegacy;
   bool m_legacyChanged = false;
   std::shared_ptr<const TableMap> m_pendingTableMap;
   bool m_tableMapChanged = false;
   std::shared_ptr<const Palette> m_autoPalette;
   bool m_appliedAutoColors = true; // render thread

   std::function<float()> m_audioProvider;
   std::mutex m_audioMutex;

   void AnnounceTestPattern(double now);
   int m_loggedFallback = -1; // render thread: generic effects state last logged
   TestPatternLayer::Pattern m_announcedPattern = TestPatternLayer::Pattern::Off; // render thread
   size_t m_announcedZone = SIZE_MAX;

   // Display analysis (render thread) and the palette slots its live colors may replace
   void ApplyDmdColors(double now);
   double m_dmdColorLogTime = -10.0;
   Color m_dmdLoggedMain { -1.f, -1.f, -1.f }, m_dmdLoggedSecond { -1.f, -1.f, -1.f };
   DmdProvider m_dmdProvider;
   std::mutex m_dmdMutex;
   DmdAnalyzer m_dmd;
   DmdStats m_dmdStats;
   Palette m_basePalette;               // palette without the live colors
   std::vector<std::string> m_liveSlots; // slots the display colors may change ("accent", "highlight")
   bool m_liveApplied = false;
   std::vector<std::pair<EventKey, int>> m_dmdEvents;

   std::thread m_thread;
   std::atomic<bool> m_running { false };
   std::atomic<bool> m_stop { false };

   mutable std::mutex m_statusMutex;
   EngineStatus m_status;
   std::vector<Color> m_snapshot;
};

} // namespace teensyfx
