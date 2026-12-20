// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/LedFx.h"
#include "teensyfx/DofConvert.h"
#include "teensyfx/Effects.h"
#include "teensyfx/Log.h"
#include "teensyfx/Util.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <set>

namespace teensyfx {

namespace {

// Accepts a string or an array of strings
std::vector<std::string> StringList(const JsonValue& v)
{
   std::vector<std::string> out;
   if (v.IsString())
      out.push_back(v.AsString());
   for (const JsonValue& item : v.Items())
      if (item.IsString())
         out.push_back(item.AsString());
   return out;
}

void CheckKeys(const JsonValue& obj, const std::set<std::string>& known, const std::string& where, ParseReport& report)
{
   for (const auto& [key, value] : obj.Members())
      if (!known.count(key) && key.rfind('$', 0) != 0 && key.rfind('_', 0) != 0) // "$schema", "_comment" are allowed
         report.warnings.push_back(where + ": unknown key '" + key + "' (ignored)");
}

bool ParseTrigger(const JsonValue& v, TriggerSpec& out, const std::string& where, ParseReport& report)
{
   std::vector<std::string> events;
   std::string mode;
   if (v.IsString())
   {
      const std::string s = ToLower(Trim(v.AsString()));
      if (s == "always" || s == "game_start" || s == "idle")
         mode = s;
      else
         events = Split(v.AsString(), '|');
   }
   else if (v.IsObject())
   {
      CheckKeys(v, { "events", "event", "mode", "after_ms" }, where + ".trigger", report);
      for (const std::string& e : StringList(v.Has("events") ? v["events"] : v["event"]))
         for (const std::string& part : Split(e, '|'))
            events.push_back(part);
      mode = ToLower(v["mode"].AsString(""));
      out.idleMs = std::max(0, v["after_ms"].AsInt(out.idleMs));
   }
   else if (!v.IsNull())
   {
      report.error = where + ": trigger must be a string or an object";
      return false;
   }

   if (mode.empty() || mode == "rise" || mode == "on") out.mode = TriggerSpec::Mode::Rise;
   else if (mode == "fall" || mode == "off") out.mode = TriggerSpec::Mode::Fall;
   else if (mode == "while" || mode == "hold") out.mode = TriggerSpec::Mode::While;
   else if (mode == "follow") out.mode = TriggerSpec::Mode::Follow;
   else if (mode == "always") out.mode = TriggerSpec::Mode::Always;
   else if (mode == "game_start") out.mode = TriggerSpec::Mode::GameStart;
   else if (mode == "idle") out.mode = TriggerSpec::Mode::Idle;
   else
   {
      report.error = where + ": unknown trigger mode '" + mode + "' (rise, fall, while, follow, always, game_start, idle)";
      return false;
   }
   // idle without events: quiet means no switch changed (lamps and flashers keep blinking in attract mode)
   if (out.mode == TriggerSpec::Mode::Idle && events.empty())
      events.push_back("W*");

   for (const std::string& raw : events)
   {
      const std::string e = Trim(raw);
      if (e.empty())
         continue;
      if (e.size() == 2 && e[1] == '*' && std::isalpha(static_cast<unsigned char>(e[0])))
      {
         out.anyOfType.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(e[0]))));
         continue;
      }
      const auto key = ParseEventKey(e);
      if (!key)
      {
         report.error = where + ": invalid event '" + e + "' (expected a letter and a number, like S12, W43, L56, E101, a letter and * for any: S*, or dmd_scene / dmd_flash)";
         return false;
      }
      out.events.push_back(*key);
   }
   const bool needsEvents = out.mode != TriggerSpec::Mode::Always && out.mode != TriggerSpec::Mode::GameStart;
   if (needsEvents && !out.HasEvents())
   {
      report.error = where + ": the trigger has no events";
      return false;
   }
   return true;
}

bool ParseColorField(const JsonValue& v, ColorRef& out, const std::string& where, ParseReport& report)
{
   if (v.IsNull())
      return true;
   if (!v.IsString() || !ColorRef::Parse(v.AsString(), out))
   {
      report.error = where + ": invalid color " + (v.IsString() ? "'" + v.AsString() + "'" : std::string("value")) + " (use \"#rrggbb\", a color name or \"$palette.slot\")";
      return false;
   }
   return true;
}

bool ParseEffect(const JsonValue& v, EffectSpec& e, const std::string& where, ParseReport& report)
{
   if (!v.IsObject())
   {
      report.error = where + ": an effect must be an object";
      return false;
   }
   CheckKeys(v, { "id", "type", "trigger", "zones", "color", "color2", "blend", "opacity", "duration_ms", "fade_in_ms", "fade_out_ms", "speed", "max_instances", "retrigger", "cooldown_ms", "params", "colors", "colors2", "color_ms", "color_hold_ms", "color_loop", "repeat_ms", "window_ms", "window_fade_ms" },
      where, report);
   e.id = v["id"].AsString("");
   const std::string label = e.id.empty() ? where : where + " (" + e.id + ")";
   e.type = ToLower(v["type"].AsString(""));
   if (e.type.empty())
   {
      report.error = label + ": missing effect type";
      return false;
   }
   if (!ParseTrigger(v["trigger"], e.trigger, label, report))
      return false;
   e.zones = StringList(v["zones"]);
   if (e.zones.empty())
      e.zones.push_back("all");
   e.color = ColorRef(Color::White());
   e.color2 = ColorRef(Color::Black());
   if (!ParseColorField(v["color"], e.color, label + ".color", report) || !ParseColorField(v["color2"], e.color2, label + ".color2", report))
      return false;
   if (v.Has("blend"))
   {
      const auto mode = ParseBlendMode(v["blend"].AsString(""));
      if (!mode)
      {
         report.error = label + ": unknown blend mode '" + v["blend"].AsString("") + "' (normal, add, max, multiply, screen)";
         return false;
      }
      e.blend = *mode;
   }
   e.opacity = std::clamp(v["opacity"].AsFloat(1.f), 0.f, 4.f);
   const bool endlessByDefault = e.trigger.mode == TriggerSpec::Mode::While || e.trigger.mode == TriggerSpec::Mode::Follow || e.trigger.mode == TriggerSpec::Mode::Always
      || e.trigger.mode == TriggerSpec::Mode::Idle;
   e.durationMs = std::max(0, v["duration_ms"].AsInt(endlessByDefault ? 0 : 500));
   e.fadeInMs = std::max(0, v["fade_in_ms"].AsInt(0));
   e.fadeOutMs = std::max(0, v["fade_out_ms"].AsInt(endlessByDefault ? 150 : 0));
   e.speed = std::clamp(v["speed"].AsFloat(1.f), 0.01f, 100.f);
   e.maxInstances = std::clamp(v["max_instances"].AsInt(8), 1, 64);
   e.cooldownMs = std::max(0, v["cooldown_ms"].AsInt(0));
   // Time slots: "repeat_ms": 36000, "window_ms": [8000, 14000] (scenes of a sequence)
   if (v.Has("window_ms") || v.Has("repeat_ms"))
   {
      const JsonValue& w = v["window_ms"];
      e.repeatMs = std::max(0, v["repeat_ms"].AsInt(0));
      if (!w.IsArray() || w.Size() != 2 || e.repeatMs <= 0)
      {
         report.error = label + ": time slots need \"repeat_ms\" (the cycle) and \"window_ms\": [start, end] within it";
         return false;
      }
      e.windowStartMs = std::clamp(w[0].AsInt(0), 0, e.repeatMs);
      e.windowEndMs = std::clamp(w[1].AsInt(e.repeatMs), e.windowStartMs, e.repeatMs);
      e.windowFadeMs = std::max(0, v["window_fade_ms"].AsInt(500));
   }
   // Color lists: fade through several colors
   const auto parseSequence = [&](const char* key, ColorSequence& seq) {
      const JsonValue& list = v[key];
      if (list.IsNull())
         return true;
      if (!list.IsArray() || list.Size() == 0)
      {
         report.error = label + "." + key + ": must be a list of colors, e.g. [\"red\", \"#ffd000\", \"$palette.accent\"]";
         return false;
      }
      for (size_t i = 0; i < list.Size(); i++)
      {
         ColorRef c;
         if (!ParseColorField(list[i], c, label + "." + key + "[" + std::to_string(i) + "]", report))
            return false;
         seq.colors.push_back(c);
      }
      const size_t n = seq.colors.size();
      seq.loop = v["color_loop"].AsBool(e.durationMs == 0);
      seq.holdMs = std::max(0.f, v["color_hold_ms"].AsFloat(0.f));
      // default: timed effects go through the list once over their duration, endless ones take 1 s per color
      float step = 1000.f;
      if (e.durationMs > 0 && n > 1)
         step = static_cast<float>(e.durationMs) / static_cast<float>(seq.loop ? n : n - 1);
      seq.fadeMs = std::max(0.f, v["color_ms"].AsFloat(std::max(1.f, step - seq.holdMs)));
      return true;
   };
   if (!parseSequence("colors", e.colors) || !parseSequence("colors2", e.colors2))
      return false;
   if (!e.colors.Empty() && v.Has("color"))
      report.warnings.push_back(label + ": \"colors\" replaces \"color\"");
   const std::string rt = ToLower(v["retrigger"].AsString("stack"));
   if (rt == "stack") e.retrigger = Retrigger::Stack;
   else if (rt == "restart") e.retrigger = Retrigger::Restart;
   else if (rt == "ignore") e.retrigger = Retrigger::Ignore;
   else
   {
      report.error = label + ": unknown retrigger '" + rt + "' (stack, restart, ignore)";
      return false;
   }
   e.params = v["params"].IsObject() ? v["params"] : JsonValue::MakeObject();

   // Validate the effect type and its parameters now, so authors get feedback when loading
   auto effect = CreateEffect(e.type);
   if (!effect)
   {
      std::string types;
      for (const std::string& t : EffectTypes())
         types += (types.empty() ? "" : ", ") + t;
      report.error = label + ": unknown effect type '" + e.type + "' (" + types + ")";
      return false;
   }
   std::vector<std::string> warnings;
   effect->Configure(e.params, warnings);
   for (const std::string& w : warnings)
      report.warnings.push_back(label + ": " + w);
   return true;
}

} // namespace

bool TriggerSpec::Matches(EventKey key) const
{
   if (std::find(events.begin(), events.end(), key) != events.end())
      return true;
   return std::find(anyOfType.begin(), anyOfType.end(), EventKeyType(key)) != anyOfType.end();
}


int LedFxPack::MatchScore(const std::string& rom, const std::string& tableName, const std::string& vpsId) const
{
   int score = 0;
   if (!vpsId.empty())
      for (const std::string& id : match.vpsIds)
         if (id == vpsId)
            score = std::max(score, 1000);
   const std::string r = ToLower(rom);
   if (!r.empty())
      for (const std::string& m : match.roms)
      {
         const std::string mm = ToLower(m);
         if (mm == r)
            score = std::max(score, 900);
         else if (!mm.empty() && r.size() > mm.size() && r.rfind(mm, 0) == 0 && (r[mm.size()] == '_' || std::isdigit(static_cast<unsigned char>(r[mm.size()]))))
            score = std::max(score, 500 + static_cast<int>(mm.size()));
      }
   if (!tableName.empty())
      for (const std::string& t : match.tables)
         if (IEquals(t, tableName))
            score = std::max(score, 800);
   return score;
}

bool ParseLedFx(const JsonValue& root, LedFxPack& out, ParseReport& report)
{
   if (!root.IsObject())
   {
      report.error = "a .ledfx file must be a JSON object";
      return false;
   }
   CheckKeys(root, { "format", "format_version", "name", "author", "version", "description", "match", "palette", "legacy", "fallback", "effects" }, "pack", report);
   if (root.Has("format") && root["format"].AsString("") != "ledfx")
   {
      report.error = "not a ledfx pack (format is '" + root["format"].AsString("") + "')";
      return false;
   }
   LedFxPack p;
   p.formatVersion = root["format_version"].AsInt(1);
   if (p.formatVersion > 1)
      report.warnings.push_back("pack format version " + std::to_string(p.formatVersion) + " is newer than this plugin supports (1), some features may be ignored");
   p.name = root["name"].AsString("");
   p.author = root["author"].AsString("");
   p.version = root["version"].AsString("");
   p.description = root["description"].AsString("");

   const JsonValue& m = root["match"];
   CheckKeys(m, { "roms", "tables", "vps_ids" }, "match", report);
   p.match.roms = StringList(m["roms"]);
   p.match.tables = StringList(m["tables"]);
   p.match.vpsIds = StringList(m["vps_ids"]);

   for (const auto& [slot, value] : root["palette"].Members())
   {
      if (value.IsString() && IEquals(value.AsString(), "auto"))
      {
         p.autoSlots.push_back(ToLower(slot));
         continue;
      }
      ColorRef ref;
      if (!value.IsString() || !ColorRef::Parse(value.AsString(), ref) || ref.IsToken())
      {
         report.error = "palette." + slot + ": expected a color (\"#rrggbb\" or a color name) or \"auto\"";
         return false;
      }
      p.palette.Set(slot, ref.Resolve(p.palette));
   }

   const JsonValue& legacy = root["legacy"];
   CheckKeys(legacy, { "enabled", "mix", "smoothing_ms" }, "legacy", report);
   p.legacy.enabled = legacy["enabled"].AsBool(true);
   p.legacy.mix = std::clamp(legacy["mix"].AsFloat(1.f), 0.f, 1.f);
   p.legacy.smoothingMs = std::max(0, legacy["smoothing_ms"].AsInt(0));

   const JsonValue& fallback = root["fallback"];
   CheckKeys(fallback, { "enabled" }, "fallback", report);
   p.fallback.enabled = fallback["enabled"].AsBool(false);

   const JsonValue& effects = root["effects"];
   if (!effects.IsNull() && !effects.IsArray())
   {
      report.error = "effects must be an array";
      return false;
   }
   for (size_t i = 0; i < effects.Size(); i++)
   {
      if (dof::IsAreaEffect(effects[i]))
      {
         dof::AreaEffect area;
         std::string error;
         if (!dof::AreaEffectFromJson(effects[i], area, error))
         {
            report.error = "effects[" + std::to_string(i) + "]" + (area.id.empty() && effects[i]["id"].IsString() ? " (" + effects[i]["id"].AsString() + ")" : "") + ": " + error;
            return false;
         }
         p.areaEffects.push_back(effects[i]);
         continue;
      }
      EffectSpec e;
      if (!ParseEffect(effects[i], e, "effects[" + std::to_string(i) + "]", report))
         return false;
      p.effects.push_back(std::move(e));
   }
   out = std::move(p);
   return true;
}

bool LoadLedFxFile(const std::string& path, LedFxPack& out, ParseReport& report)
{
   JsonValue root;
   JsonError err;
   if (!ParseJsonFile(path, root, err))
   {
      report.error = err.ToString();
      return false;
   }
   if (!ParseLedFx(root, out, report))
      return false;
   out.sourcePath = path;
   if (out.name.empty())
      out.name = PathToUtf8(PathFromUtf8(path).filename());
   return true;
}

bool PackLibrary::AddFile(const std::string& path)
{
   auto pack = std::make_shared<LedFxPack>();
   ParseReport report;
   if (!LoadLedFxFile(path, *pack, report))
   {
      LogWarn("Pack " + path + " not loaded: " + report.error);
      return false;
   }
   for (const std::string& w : report.warnings)
      LogWarn("Pack " + path + ": " + w);
   m_packs.push_back(std::move(pack));
   return true;
}

int PackLibrary::ScanFolder(const std::string& folder)
{
   int count = 0;
   std::error_code ec;
   const auto dir = PathFromUtf8(folder);
   if (!std::filesystem::is_directory(dir, ec))
      return 0;
   for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
   {
      const std::string name = ToLower(PathToUtf8(entry.path().filename()));
      if (entry.is_regular_file(ec) && name.size() > 11 && name.compare(name.size() - 11, 11, ".ledfx.json") == 0)
         count += AddFile(PathToUtf8(entry.path())) ? 1 : 0;
   }
   return count;
}

std::shared_ptr<const LedFxPack> PackLibrary::FindBest(const std::string& rom, const std::string& tableName, const std::string& vpsId) const
{
   std::shared_ptr<const LedFxPack> best;
   int bestScore = 0;
   for (const auto& p : m_packs)
   {
      const int s = p->MatchScore(rom, tableName, vpsId);
      if (s > bestScore)
      {
         best = p;
         bestScore = s;
      }
   }
   return best;
}

} // namespace teensyfx
