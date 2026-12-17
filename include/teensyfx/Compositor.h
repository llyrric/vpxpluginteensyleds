// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - layered compositor.
//
// Layers are painted in order onto one canvas (painter's algorithm), each effect with its own
// blend mode; a layer's mix scales the opacity of everything it paints:
//   Layer 0  legacy      DOF config effects (directoutputconfig*.ini + shapes), re-implemented
//   Layer 1  fallback    generic reactive effects for tables without a pack
//   Layer 2  effects     custom procedural effects from the table's .ledfx pack
//   (debug)  test        hardware test patterns, replaces everything when active
#pragma once

#include "teensyfx/DofEngine.h"
#include "teensyfx/Effects.h"
#include "teensyfx/Events.h"
#include "teensyfx/LedFx.h"

#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace teensyfx {

class Layer
{
public:
   virtual ~Layer() = default;
   [[nodiscard]] virtual const char* Name() const = 0;
   // Called each frame with the events of the frame (already applied to ctx.state)
   virtual void Update(const RenderContext& ctx, const std::vector<GameEvent>& events) { (void)ctx; (void)events; }
   virtual void Render(const RenderContext& ctx, Canvas& canvas) = 0;
   virtual void Reset() { }

   float mix = 1.f;
   bool enabled = true;
};

// Runs a list of effect specs: triggers -> instances -> pixels
class EffectLayer : public Layer
{
public:
   explicit EffectLayer(const char* name) : m_name(name) { }
   [[nodiscard]] const char* Name() const override { return m_name; }

   // Prepares the effects for a layout (resolves zones, creates effect objects). Problems go to warnings.
   void Load(const std::vector<EffectSpec>& specs, const CabinetLayout& layout, std::vector<std::string>& warnings);
   void Update(const RenderContext& ctx, const std::vector<GameEvent>& events) override;
   void Render(const RenderContext& ctx, Canvas& canvas) override;
   void Reset() override;
   // Starts an effect manually (CLI / tests)
   void Fire(size_t effectIndex, const RenderContext& ctx, float intensity = 1.f);
   [[nodiscard]] size_t ActiveInstances() const { return m_instances.size(); }
   [[nodiscard]] size_t EffectCount() const { return m_effects.size(); }

private:
   struct Prepared
   {
      EffectSpec spec;
      std::unique_ptr<Effect> effect;
      std::vector<int> pixels;   // pixel indices covered
   };
   struct Instance
   {
      size_t effect = 0;
      double start = 0.0;
      double releaseAt = -1.0;   // when the trigger released (While/Follow), -1 while held
      float intensity = 1.f;
      uint32_t seed = 0;
      bool held = false;         // While/Follow/Always instances
   };
   void Start(size_t effectIndex, double now, float intensity, bool held);
   [[nodiscard]] bool AnyOn(const Prepared& p, const GameState& state) const;
   [[nodiscard]] float FollowLevel(const Prepared& p, const GameState& state) const;

   const char* m_name;
   std::vector<Prepared> m_effects;
   std::vector<Instance> m_instances;
   std::vector<bool> m_startedAlways;
   std::unordered_map<EventKey, int> m_lastValues;
   std::mt19937 m_rng { 1234u };
};

// Layer 0: the table's DOF config effects (directoutputconfig<N>.ini), run by dof::Runtime
class LegacyDofLayer : public Layer
{
public:
   [[nodiscard]] const char* Name() const override { return "legacy"; }
   // Installs the runtime of the current table (nullptr = none). Render thread only.
   void SetRuntime(std::shared_ptr<dof::Runtime> runtime, const CabinetLayout& layout, double now);
   void Update(const RenderContext& ctx, const std::vector<GameEvent>& events) override;
   void Render(const RenderContext& ctx, Canvas& canvas) override;
   void Reset() override;
   [[nodiscard]] bool HasRuntime() const { return m_runtime != nullptr; }

private:
   std::shared_ptr<dof::Runtime> m_runtime;
   struct Binding { dof::Toy* toy; int pixelBase; };
   std::vector<Binding> m_bindings;
   std::vector<float> m_rgb;
};

class TestPatternLayer : public Layer
{
public:
   enum class Pattern { Off = 0, ZoneColors = 1, Chase = 2, Rgb = 3, White = 4 };
   [[nodiscard]] const char* Name() const override { return "test"; }
   void Render(const RenderContext& ctx, Canvas& canvas) override;
   Pattern pattern = Pattern::Off;
};

class Compositor
{
public:
   void Configure(const CabinetLayout& layout);
   Layer& Add(std::unique_ptr<Layer> layer);
   [[nodiscard]] Layer* Find(std::string_view name) const;
   void Update(const RenderContext& ctx, const std::vector<GameEvent>& events);
   const Canvas& Render(const RenderContext& ctx);
   void Reset();

private:
   std::vector<std::unique_ptr<Layer>> m_layers;
   Canvas m_canvas;
};

} // namespace teensyfx
