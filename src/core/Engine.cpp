// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Engine.h"
#include "teensyfx/Log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace teensyfx {

Engine::Engine()
{
   auto legacy = std::make_unique<LegacyDofLayer>();
   m_legacyLayer = legacy.get();
   m_compositor.Add(std::move(legacy));
   auto fallback = std::make_unique<EffectLayer>("fallback");
   m_fallbackLayer = fallback.get();
   m_compositor.Add(std::move(fallback));
   auto effects = std::make_unique<EffectLayer>("effects");
   m_effectsLayer = effects.get();
   m_compositor.Add(std::move(effects));
   auto test = std::make_unique<TestPatternLayer>();
   m_testLayer = test.get();
   m_compositor.Add(std::move(test));
}

Engine::~Engine()
{
   Stop();
}

bool Engine::Start(const CabinetLayout& layout, const std::string& portOverride, bool dryRun)
{
   Stop();
   m_layout = layout;
   m_port = portOverride.empty() ? layout.port : portOverride;
   m_dryRun = dryRun;
   m_mapper.Build(m_layout);
   m_compositor.Configure(m_layout);
   m_compositor.Reset();
   m_state.Reset();
   m_events.Clear();
   m_dmd.Reset();
   m_announcedPattern = TestPatternLayer::Pattern::Off;
   m_announcedZone = SIZE_MAX;
   m_loggedFallback = -1;
   m_dmdColorLogTime = -10.0;
   m_dmdLoggedMain = m_dmdLoggedSecond = Color(-1.f, -1.f, -1.f);
   m_liveApplied = false;
   {
      // effects are prepared for the layout: reload the packs on the first frame
      std::lock_guard lock(m_packMutex);
      m_packChanged = true;
   }
   m_loadedFallback.reset();
   {
      std::lock_guard lock(m_statusMutex);
      m_status = {};
      m_status.port = m_port;
   }
   bool ok = true;
   if (!m_dryRun)
   {
      if (m_port.empty())
      {
         LogError("No controller port set (cabinet_layout.json controller.port or the COM port setting)");
         return false;
      }
      ok = TryConnect();
   }
   m_stop = false;
   m_running = true;
   m_thread = std::thread(&Engine::Run, this);
   return ok;
}

void Engine::Stop()
{
   if (m_thread.joinable())
   {
      m_stop = true;
      m_thread.join();
   }
   m_running = false;
   m_driver.Disconnect(true);
}

void Engine::SetPack(std::shared_ptr<const LedFxPack> pack)
{
   std::lock_guard lock(m_packMutex);
   m_pendingPack = std::move(pack);
   m_packChanged = true;
}

void Engine::SetFallback(std::shared_ptr<const LedFxPack> pack)
{
   std::lock_guard lock(m_packMutex);
   m_fallbackPack = std::move(pack);
   m_packChanged = true; // reloaded with the pack (they share the palette)
}

void Engine::SetLegacy(std::shared_ptr<dof::Runtime> runtime)
{
   std::lock_guard lock(m_packMutex);
   m_pendingLegacy = std::move(runtime);
   m_legacyChanged = true;
}

void Engine::SetTableMap(std::shared_ptr<const TableMap> map)
{
   std::lock_guard lock(m_packMutex);
   m_pendingTableMap = std::move(map);
   m_tableMapChanged = true;
}

void Engine::SetAutoPalette(std::shared_ptr<const Palette> palette)
{
   std::lock_guard lock(m_packMutex);
   m_autoPalette = std::move(palette);
   m_packChanged = true; // the palette is merged with the packs'
}

void Engine::SetAudioLevelProvider(std::function<float()> provider)
{
   std::lock_guard lock(m_audioMutex);
   m_audioProvider = std::move(provider);
}

void Engine::SetDmdProvider(DmdProvider provider)
{
   std::lock_guard lock(m_dmdMutex);
   m_dmdProvider = std::move(provider);
}

DmdStats Engine::DmdStatistics() const
{
   std::lock_guard lock(m_statusMutex);
   return m_dmdStats;
}

// Live display colors replace the palette's accent and highlight, unless a pack set them itself
void Engine::ApplyDmdColors(double now)
{
   const float w = m_settings.autoColors ? m_dmd.ColorWeight() : 0.f;
   // log the live colors when they change (at most every 5 s), to check them against the DMD
   if (w > 0.5f && now - m_dmdColorLogTime >= 5.0)
   {
      const Color main = m_dmd.MainColor(), second = m_dmd.SecondColor();
      const Color d = main - m_dmdLoggedMain, d2 = second - m_dmdLoggedSecond;
      if (std::max({ std::abs(d.r), std::abs(d.g), std::abs(d.b), std::abs(d2.r), std::abs(d2.g), std::abs(d2.b) }) > 0.15f)
      {
         auto hex = [](const Color& c) {
            char b[8];
            std::snprintf(b, sizeof(b), "#%02x%02x%02x", static_cast<int>(std::clamp(c.r, 0.f, 1.f) * 255.f + 0.5f), static_cast<int>(std::clamp(c.g, 0.f, 1.f) * 255.f + 0.5f),
               static_cast<int>(std::clamp(c.b, 0.f, 1.f) * 255.f + 0.5f));
            return std::string(b);
         };
         LogInfo("DMD colors: main " + hex(main) + ", second " + hex(second) + (m_settings.autoColors ? "" : " (not used: colors from the table art are off)"));
         m_dmdLoggedMain = main;
         m_dmdLoggedSecond = second;
         m_dmdColorLogTime = now;
      }
   }
   if (w <= 0.f && !m_liveApplied)
      return;
   m_palette = m_basePalette;
   m_liveApplied = w > 0.f;
   if (!m_liveApplied)
      return;
   for (const std::string& slot : m_liveSlots)
   {
      // the DMD's main color goes to accent (switch sparks), the second one to highlight (edges of solenoid bursts)
      const Color live = slot == "accent" ? m_dmd.MainColor() : m_dmd.SecondColor();
      const Color base = m_basePalette.Get(slot);
      m_palette.Set(slot, base + (live - base) * w);
   }
}

// Test patterns that identify hardware say what is where (log, and on screen through the notifier)
void Engine::AnnounceTestPattern(double now)
{
   using Pattern = TestPatternLayer::Pattern;
   const Pattern pattern = m_testLayer->pattern;
   if (pattern != m_announcedPattern)
   {
      m_announcedPattern = pattern;
      m_announcedZone = SIZE_MAX;
      for (const std::string& line : TestPatternLayer::Legend(pattern, m_layout))
         LogInfo("Test pattern: " + line);
      if (pattern == Pattern::Outputs && m_notifier)
      {
         std::string msg = "TeensyFX outputs:";
         for (int o = 0; o < 8; o++)
            if (m_layout.outputLengths[static_cast<size_t>(o)] > 0)
               msg += " " + std::to_string(o + 1) + "=pin " + std::to_string(TestPatternLayer::OutputPin(o)) + " " + TestPatternLayer::OutputColorName(o) + ",";
         msg.pop_back();
         m_notifier(msg);
      }
   }
   if (pattern == Pattern::ZoneByZone && !m_layout.zones.empty())
   {
      const size_t zone = TestPatternLayer::CycleZone(now, m_layout.zones.size());
      if (zone != m_announcedZone)
      {
         m_announcedZone = zone;
         const std::string msg = "TeensyFX test: " + m_layout.zones[zone].name;
         LogInfo(msg);
         if (m_notifier)
            m_notifier(msg);
      }
   }
}

EngineStatus Engine::Status() const
{
   std::lock_guard lock(m_statusMutex);
   return m_status;
}

std::vector<Color> Engine::SnapshotCanvas() const
{
   std::lock_guard lock(m_statusMutex);
   return m_snapshot;
}

bool Engine::TryConnect()
{
   const bool ok = m_driver.Connect(m_port, m_layout.outputLengths);
   std::string msg;
   if (ok)
   {
      int leds = 0;
      for (int l : m_layout.outputLengths)
         leds += l;
      msg = "TeensyFX: connected on " + m_port + " (" + std::to_string(leds) + " LEDs)";
   }
   else
      msg = "TeensyFX: " + m_port + " - " + m_driver.LastError();
   {
      std::lock_guard lock(m_statusMutex);
      m_status.connected = ok;
      m_status.message = msg;
   }
   if (m_notifier)
      m_notifier(msg);
   return ok;
}

void Engine::ApplyPack(const RenderContext& ctx)
{
   std::shared_ptr<const LedFxPack> pack, fallback;
   std::shared_ptr<const Palette> autoPalette;
   {
      std::lock_guard lock(m_packMutex);
      pack = m_pendingPack;
      fallback = m_fallbackPack;
      autoPalette = m_autoPalette;
      m_packChanged = false;
   }
   m_appliedAutoColors = m_settings.autoColors;
   if (!m_appliedAutoColors)
      autoPalette.reset();
   // palette: defaults < table art colors < generic effects pack < table pack (except the slots it wants "auto")
   m_palette = Palette();
   if (autoPalette)
      m_palette.Merge(*autoPalette);
   if (fallback)
      m_palette.Merge(fallback->palette);
   std::vector<std::string> warnings;
   if (fallback != m_loadedFallback)
   {
      m_loadedFallback = fallback;
      std::vector<std::string> fw;
      m_fallbackLayer->Load(fallback ? fallback->effects : std::vector<EffectSpec> {}, m_layout, fw);
      for (const std::string& w : fw)
         LogWarn("Generic effects: " + w);
      if (fallback)
         LogInfo("Generic effects '" + fallback->name + "': " + std::to_string(m_fallbackLayer->EffectCount()) + " effects" + (fallback->sourcePath.empty() ? " (built-in)" : " (" + fallback->sourcePath + ")"));
   }
   if (pack)
   {
      m_palette.Merge(pack->palette);
      if (autoPalette)
         for (const std::string& slot : pack->autoSlots)
            if (const auto c = autoPalette->Find(slot))
               m_palette.Set(slot, *c);
      m_effectsLayer->Load(pack->effects, m_layout, warnings);
      LogInfo("Pack '" + pack->name + "' active: " + std::to_string(m_effectsLayer->EffectCount()) + " effects" + (pack->areaEffects.empty() ? std::string() : " + " + std::to_string(pack->areaEffects.size()) + " area effects (layer 0)") + (pack->sourcePath.empty() ? "" : " (" + pack->sourcePath + ")"));
   }
   else
      m_effectsLayer->Load({}, m_layout, warnings);
   for (const std::string& w : warnings)
      LogWarn("Pack: " + w);
   // layer 0 runs what the plugin built for the table: its DOF config line and / or its file's "area" effects
   m_legacyLayer->enabled = true;
   // slots the live display colors may change: not the ones a pack sets itself (unless it asks for "auto")
   m_basePalette = m_palette;
   m_liveApplied = false;
   m_liveSlots.clear();
   for (const char* slot : { "accent", "highlight" })
   {
      const bool fallbackSets = fallback && fallback->palette.Find(slot);
      const bool packSets = pack && pack->palette.Find(slot)
         && std::find(pack->autoSlots.begin(), pack->autoSlots.end(), slot) == pack->autoSlots.end();
      if (!fallbackSets && !packSets)
         m_liveSlots.emplace_back(slot);
   }
   (void)ctx;
}

void Engine::Run()
{
   using clock = std::chrono::steady_clock;
   std::vector<GameEvent> events;
   std::array<std::vector<uint8_t>, 8> wire;
   auto next = clock::now();
   double lastTime = NowSeconds();
   double nextRetry = NowSeconds() + 3.0;
   double fpsWindowStart = NowSeconds();
   int fpsFrames = 0;
   std::shared_ptr<const LedFxPack> currentPack;

   while (!m_stop)
   {
      const int fps = std::clamp(m_settings.fps.load(), 10, 240);
      const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(1.0 / fps));
      const double now = NowSeconds();

      RenderContext ctx;
      ctx.time = now;
      ctx.dt = static_cast<float>(now - lastTime);
      ctx.layout = &m_layout;
      ctx.palette = &m_palette;
      ctx.state = &m_state;
      {
         std::lock_guard lock(m_audioMutex);
         ctx.audioLevel = m_audioProvider ? std::clamp(m_audioProvider(), 0.f, 1.f) : 0.f;
      }
      lastTime = now;

      bool packChanged;
      {
         std::lock_guard lock(m_packMutex);
         if (m_settings.autoColors != m_appliedAutoColors)
            m_packChanged = true; // "Colors from the table art" switched
         packChanged = m_packChanged;
         if (packChanged)
            currentPack = m_pendingPack;
      }
      if (packChanged)
         ApplyPack(ctx);

      std::shared_ptr<dof::Runtime> newLegacy;
      bool legacyChanged;
      {
         std::lock_guard lock(m_packMutex);
         legacyChanged = m_legacyChanged;
         if (legacyChanged)
         {
            newLegacy = std::move(m_pendingLegacy);
            m_pendingLegacy.reset();
            m_legacyChanged = false;
         }
      }
      if (legacyChanged)
      {
         m_legacyLayer->SetRuntime(newLegacy, m_layout, now);
         // bring it up to date with the table state seen so far
         if (newLegacy)
            for (const auto& [key, value] : m_state.Snapshot())
               newLegacy->SetElement(EventKeyType(key), EventKeyIndex(key), value, now * 1000.0);
      }

      {
         std::shared_ptr<const TableMap> map;
         bool changed;
         {
            std::lock_guard lock(m_packMutex);
            changed = m_tableMapChanged;
            m_tableMapChanged = false;
            map = m_pendingTableMap;
         }
         if (changed)
         {
            m_fallbackLayer->SetTableMap(map);
            m_effectsLayer->SetTableMap(map);
         }
      }

      m_events.Drain(events);
      // the display: reactions (dmd_scene / dmd_flash events) and live colors
      {
         std::lock_guard lock(m_dmdMutex);
         if (m_dmdProvider)
            m_dmdProvider(m_dmd, now);
      }
      m_dmdEvents.clear();
      m_dmd.Tick(now, m_dmdEvents);
      for (const auto& [key, value] : m_dmdEvents)
         events.push_back({ key, value, now });
      ApplyDmdColors(now);
      for (const GameEvent& e : events)
         m_state.Apply(e);

      const float packLegacyMix = currentPack ? currentPack->legacy.mix : 1.f;
      m_legacyLayer->mix = std::clamp(m_settings.legacyMix.load(), 0.f, 1.f) * packLegacyMix;
      m_fallbackLayer->mix = std::clamp(m_settings.fallbackMix.load(), 0.f, 1.f);
      {
         bool on = currentPack && currentPack->fallback.enabled;
         switch (static_cast<FallbackMode>(m_settings.fallbackMode.load()))
         {
         case FallbackMode::Always: on = true; break;
         case FallbackMode::NoPack: on = on || !currentPack; break;
         case FallbackMode::NoPackNoDof: on = on || (!currentPack && !m_legacyLayer->HasRuntime()); break;
         case FallbackMode::Off: break;
         }
         if (on != m_fallbackLayer->enabled || m_loggedFallback < 0)
         {
            static const char* const why[] = { "off in the settings", "on for tables without a pack or DOF effects", "on for tables without a pack", "always on" };
            LogInfo(std::string("Generic effects: ") + (on ? "ON" : "OFF") + " - setting: " + why[std::clamp(m_settings.fallbackMode.load(), 0, 3)]
               + (currentPack ? ", table has a pack" : "") + (m_legacyLayer->HasRuntime() ? ", table has DOF effects" : ""));
            m_loggedFallback = on ? 1 : 0;
         }
         m_fallbackLayer->enabled = on;
      }
      m_effectsLayer->mix = std::clamp(m_settings.effectsMix.load(), 0.f, 4.f);
      m_testLayer->pattern = static_cast<TestPatternLayer::Pattern>(std::clamp(m_settings.testPattern.load(), 0, TestPatternLayer::kPatternCount - 1));
      AnnounceTestPattern(now);

      m_compositor.Update(ctx, events);
      const Canvas& canvas = m_compositor.Render(ctx);

      m_mapper.SetOutputCurve(m_settings.brightness.load(), m_settings.gamma.load());
      m_mapper.Map(canvas.pixels, wire);

      if (!m_dryRun)
      {
         if (m_driver.IsConnected())
         {
            if (!m_driver.SendFrame(wire))
            {
               {
                  std::lock_guard lock(m_statusMutex);
                  m_status.connected = false;
                  m_status.message = "TeensyFX: lost connection - " + m_driver.LastError();
               }
               if (m_notifier)
                  m_notifier("TeensyFX: lost the connection to the Teensy, retrying");
               nextRetry = now + 2.0;
            }
         }
         else if (now >= nextRetry)
         {
            // Quiet retries: only the first failure was notified
            const Notifier saved = m_notifier;
            m_notifier = nullptr;
            if (TryConnect() && saved)
               saved("TeensyFX: reconnected on " + m_port);
            m_notifier = saved;
            nextRetry = now + 5.0;
         }
      }

      fpsFrames++;
      {
         std::lock_guard lock(m_statusMutex);
         m_snapshot = canvas.pixels;
         m_status.frames++;
         m_status.frameMs = m_driver.LastFrameMs();
         if (now - fpsWindowStart >= 1.0)
         {
            m_status.fps = fpsFrames / (now - fpsWindowStart);
            fpsWindowStart = now;
            fpsFrames = 0;
         }
      }

      next += period;
      const auto t = clock::now();
      if (next < t - period * 4) // we fell far behind (slow serial / debugger): resync the schedule
         next = t;
      std::this_thread::sleep_until(next);
   }
   {
      std::lock_guard lock(m_statusMutex);
      m_dmdStats = m_dmd.Stats();
   }
   m_running = false;
}

} // namespace teensyfx
