// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Events.h"

#include <algorithm>
#include <cctype>
#include <chrono>

namespace teensyfx {

double NowSeconds()
{
   static const auto origin = std::chrono::steady_clock::now();
   return std::chrono::duration<double>(std::chrono::steady_clock::now() - origin).count();
}

// Synthetic events made by TeensyFX itself (type 'X'), written by name in packs
static constexpr struct { const char* name; int index; } kNamedEvents[] = {
   { "dmd_scene", 1 },
   { "dmd_flash", 2 },
};

std::optional<EventKey> ParseEventKey(std::string_view text)
{
   while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
   while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
   for (const auto& named : kNamedEvents)
   {
      const std::string_view n(named.name);
      if (text.size() == n.size()
         && std::equal(text.begin(), text.end(), n.begin(), [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; }))
         return MakeEventKey('X', named.index);
   }
   if (text.size() < 2 || !std::isalpha(static_cast<unsigned char>(text[0])))
      return std::nullopt;
   int index = 0;
   for (size_t i = 1; i < text.size(); i++)
   {
      if (!std::isdigit(static_cast<unsigned char>(text[i])))
         return std::nullopt;
      index = index * 10 + (text[i] - '0');
      if (index > 0xFFFFFF)
         return std::nullopt;
   }
   return MakeEventKey(static_cast<char>(std::toupper(static_cast<unsigned char>(text[0]))), index);
}

std::string EventKeyName(EventKey key)
{
   if (EventKeyType(key) == 'X')
      for (const auto& named : kNamedEvents)
         if (named.index == EventKeyIndex(key))
            return named.name;
   return std::string(1, EventKeyType(key)) + std::to_string(EventKeyIndex(key));
}

void EventBus::Push(char type, int index, int value)
{
   Push(MakeEventKey(static_cast<char>(std::toupper(static_cast<unsigned char>(type))), index), value);
}

void EventBus::Push(EventKey key, int value)
{
   std::lock_guard lock(m_mutex);
   if (m_pending.size() > 4096) // consumer stalled: drop the oldest to bound memory
      m_pending.erase(m_pending.begin(), m_pending.begin() + 1024);
   m_pending.push_back({ key, value, NowSeconds() });
}

void EventBus::Drain(std::vector<GameEvent>& out)
{
   out.clear();
   std::lock_guard lock(m_mutex);
   out.swap(m_pending);
}

void EventBus::Clear()
{
   std::lock_guard lock(m_mutex);
   m_pending.clear();
}

void GameState::Apply(const GameEvent& e)
{
   Entry& entry = m_values[e.key];
   if (entry.value != e.value || entry.time < 0.0)
   {
      entry.value = e.value;
      entry.time = e.time;
   }
   m_lastActivity = e.time;
}

void GameState::Reset()
{
   m_values.clear();
   m_lastActivity = -1.0;
}

int GameState::Get(EventKey key) const
{
   const auto it = m_values.find(key);
   return it == m_values.end() ? 0 : it->second.value;
}

float GameState::Level(EventKey key) const
{
   const int v = Get(key);
   if (v <= 0) return 0.f;
   if (v == 1) return 1.f;
   if (EventKeyType(key) == 'G' && v <= 8)
      return v / 8.f;
   return std::min(v, 255) / 255.f;
}

bool GameState::AnyOn(char type) const
{
   for (const auto& [k, e] : m_values)
      if (e.value != 0 && EventKeyType(k) == type)
         return true;
   return false;
}

float GameState::MaxLevel(char type) const
{
   float level = 0.f;
   for (const auto& [k, e] : m_values)
      if (e.value != 0 && EventKeyType(k) == type)
         level = std::max(level, Level(k));
   return level;
}

double GameState::LastChange(EventKey key) const
{
   const auto it = m_values.find(key);
   return it == m_values.end() ? -1.0 : it->second.time;
}

} // namespace teensyfx
