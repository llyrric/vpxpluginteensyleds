// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - game events and state, using the B2S / DOF event naming:
//   S = PinMAME solenoid, W = switch, L = lamp, G = GI string, N = mech, D = display/frame id,
//   E = B2S generic input (B2SSetData), B / C = B2S score digit / score.
// Producers push events from any thread; the render thread drains them once per frame.
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace teensyfx {

// Event key: type letter + index, e.g. S12 -> ('S' << 24) | 12
using EventKey = uint32_t;

constexpr EventKey MakeEventKey(char type, int index) { return (static_cast<uint32_t>(static_cast<unsigned char>(type)) << 24) | (static_cast<uint32_t>(index) & 0xFFFFFFu); }
inline char EventKeyType(EventKey k) { return static_cast<char>(k >> 24); }
inline int EventKeyIndex(EventKey k) { return static_cast<int>(k & 0xFFFFFFu); }
// "S12", "w43" -> key (type letters upper-cased)
std::optional<EventKey> ParseEventKey(std::string_view text);
std::string EventKeyName(EventKey key);

struct GameEvent
{
   EventKey key = 0;
   int value = 0;
   double time = 0.0; // seconds, engine clock
};

class EventBus
{
public:
   void Push(char type, int index, int value);
   void Push(EventKey key, int value);
   // Moves all pending events into out (out is cleared first)
   void Drain(std::vector<GameEvent>& out);
   void Clear();

private:
   std::mutex m_mutex;
   std::vector<GameEvent> m_pending;
};

// Latest value of every event key seen during the game (render thread only)
class GameState
{
public:
   void Apply(const GameEvent& e);
   void Reset();
   [[nodiscard]] int Get(EventKey key) const;
   [[nodiscard]] bool IsOn(EventKey key) const { return Get(key) != 0; }
   // Normalized 0..1 level: 1 = on, GI strings 0..8 (VPinMAME levels), others 0..255 brightness
   [[nodiscard]] float Level(EventKey key) const;
   // Wildcards ("S*"): any element of a type on, highest level of a type
   [[nodiscard]] bool AnyOn(char type) const;
   [[nodiscard]] float MaxLevel(char type) const;
   [[nodiscard]] double LastChange(EventKey key) const;
   [[nodiscard]] double LastActivity() const { return m_lastActivity; }
   // Current non-zero values (to bring a late started consumer up to date)
   [[nodiscard]] std::vector<std::pair<EventKey, int>> Snapshot() const
   {
      std::vector<std::pair<EventKey, int>> out;
      for (const auto& [k, e] : m_values)
         if (e.value != 0)
            out.emplace_back(k, e.value);
      return out;
   }

private:
   struct Entry { int value = 0; double time = -1.0; };
   std::unordered_map<EventKey, Entry> m_values;
   double m_lastActivity = -1.0;
};

// Engine-wide clock (seconds since process start, monotonic)
double NowSeconds();

} // namespace teensyfx
