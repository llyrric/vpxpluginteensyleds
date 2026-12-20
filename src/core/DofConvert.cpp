// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/DofConvert.h"
#include "teensyfx/Util.h"

#include <algorithm>
#include <cctype>

namespace teensyfx::dof {

namespace {

const char* ShiftName(char d)
{
   switch (d)
   {
   case 'L': return "left";
   case 'R': return "right";
   case 'U': return "up";
   case 'D': return "down";
   default: return nullptr;
   }
}

const char* AnimDirectionName(char d)
{
   switch (d)
   {
   case 'F': return "frames";
   case 'R': return "right";
   case 'D': return "down";
   default: return nullptr;
   }
}

const char* BehaviourName(char b)
{
   switch (b)
   {
   case 'L': return "loop";
   case 'O': return "once";
   default: return nullptr;
   }
}

std::string Letter(char c, const char* name) { return name ? std::string(name) : std::string(1, c); }

// "right" -> 'R'; a single letter is taken as is
bool ParseLetter(const JsonValue& v, std::initializer_list<std::pair<const char*, char>> names, char& out)
{
   if (!v.IsString())
      return false;
   const std::string s = ToLower(Trim(v.AsString()));
   for (const auto& [name, letter] : names)
      if (s == name)
      {
         out = letter;
         return true;
      }
   if (s.size() == 1 && std::isalpha(static_cast<unsigned char>(s[0])))
   {
      out = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
      return true;
   }
   return false;
}

bool ValidTriggerList(const std::string& text, std::string& error)
{
   bool any = false;
   for (const std::string& part : Split(text, '|'))
   {
      const std::string e = Trim(part);
      if (e.empty())
         continue;
      any = true;
      if (e[0] == '$' && e.size() > 1)
         continue;
      bool ok = e.size() > 1 && std::isalpha(static_cast<unsigned char>(e[0]));
      for (size_t i = 1; ok && i < e.size(); i++)
         ok = std::isdigit(static_cast<unsigned char>(e[i])) != 0;
      if (!ok)
      {
         error = "trigger element '" + e + "' is not a table element like S14, W45, L3, E120 (or $name)";
         return false;
      }
   }
   if (!any)
      error = "empty trigger";
   return any;
}

void SetIf(JsonValue& o, const char* key, int value, int def)
{
   if (value != def)
      o.Set(key, JsonValue::MakeNumber(value));
}

} // namespace

bool IsAreaEffect(const JsonValue& v) { return v.IsObject() && IEquals(v["type"].AsString(""), "area"); }

JsonValue AreaEffectToJson(const AreaEffect& e)
{
   const Setting& st = e.setting;
   JsonValue o = JsonValue::MakeObject();
   if (!e.id.empty())
      o.Set("id", JsonValue::MakeString(e.id));
   o.Set("type", JsonValue::MakeString("area"));
   switch (st.control)
   {
   case Setting::Control::FixedOn: o.Set("trigger", JsonValue::MakeString("always")); break;
   case Setting::Control::Condition:
   {
      JsonValue c = JsonValue::MakeObject();
      c.Set("condition", JsonValue::MakeString(st.condition));
      o.Set("trigger", std::move(c));
      break;
   }
   default: o.Set("trigger", JsonValue::MakeString(st.trigger)); break;
   }
   o.Set("zones", JsonValue::MakeString(e.zone));
   o.Set("layer", JsonValue::MakeNumber(e.layer));
   if (!st.colorName.empty())
      o.Set("color", JsonValue::MakeString(ToLower(st.colorName)));
   if (st.areaLeft != 0 || st.areaTop != 0 || st.areaWidth != 100 || st.areaHeight != 100)
   {
      JsonValue a = JsonValue::MakeObject();
      a.Set("left", JsonValue::MakeNumber(st.areaLeft));
      a.Set("top", JsonValue::MakeNumber(st.areaTop));
      a.Set("width", JsonValue::MakeNumber(st.areaWidth));
      a.Set("height", JsonValue::MakeNumber(st.areaHeight));
      o.Set("area", std::move(a));
   }

   // what fills the area, in DOF's order of precedence
   if (!st.shapeName.empty())
   {
      o.Set("fill", JsonValue::MakeString("shape"));
      o.Set("shape", JsonValue::MakeString(ToLower(st.shapeName)));
   }
   else if (st.isBitmap)
   {
      o.Set("fill", JsonValue::MakeString("bitmap"));
      JsonValue b = JsonValue::MakeObject();
      b.Set("file", JsonValue::MakeString(e.bitmapFile));
      b.Set("left", JsonValue::MakeNumber(st.bitmapLeft));
      b.Set("top", JsonValue::MakeNumber(st.bitmapTop));
      SetIf(b, "width", st.bitmapWidth, -1);
      SetIf(b, "height", st.bitmapHeight, -1);
      SetIf(b, "frame", st.bitmapFrame, 0);
      if (st.animStepCount > 1)
      {
         b.Set("steps", JsonValue::MakeNumber(st.animStepCount));
         SetIf(b, "step_size", st.animStepSize, 1);
         b.Set("frame_ms", JsonValue::MakeNumber(st.animFrameMs));
         b.Set("direction", JsonValue::MakeString(Letter(st.animDirection, AnimDirectionName(st.animDirection))));
         b.Set("behaviour", JsonValue::MakeString(Letter(st.animBehaviour, BehaviourName(st.animBehaviour))));
      }
      o.Set("bitmap", std::move(b));
   }
   else if (st.isPlasma)
   {
      o.Set("fill", JsonValue::MakeString("plasma"));
      if (!st.colorName2.empty())
         o.Set("color2", JsonValue::MakeString(ToLower(st.colorName2)));
      JsonValue p = JsonValue::MakeObject();
      p.Set("speed", JsonValue::MakeNumber(st.plasmaSpeed));
      p.Set("density", JsonValue::MakeNumber(st.plasmaDensity));
      o.Set("plasma", std::move(p));
   }
   else if (st.hasAreaDirection)
   {
      o.Set("fill", JsonValue::MakeString("shift"));
      JsonValue s = JsonValue::MakeObject();
      s.Set("direction", JsonValue::MakeString(Letter(st.areaDirection, ShiftName(st.areaDirection))));
      s.Set("speed", JsonValue::MakeNumber(st.areaSpeed));
      SetIf(s, "acceleration", st.areaAcceleration, 0);
      o.Set("shift", std::move(s));
   }
   else if (st.flickerDensity > 0)
   {
      o.Set("fill", JsonValue::MakeString("flicker"));
      JsonValue f = JsonValue::MakeObject();
      f.Set("density", JsonValue::MakeNumber(st.flickerDensity));
      f.Set("min_ms", JsonValue::MakeNumber(st.flickerMinMs));
      f.Set("max_ms", JsonValue::MakeNumber(st.flickerMaxMs));
      SetIf(f, "fade_ms", st.flickerFadeMs, 0);
      o.Set("flicker", std::move(f));
   }

   // timing
   if (st.durationMs > 0)
      o.Set("duration_ms", JsonValue::MakeNumber(st.durationMs));
   SetIf(o, "min_duration_ms", st.minDurationMs, 0);
   SetIf(o, "max_duration_ms", st.maxDurationMs, 0);
   SetIf(o, "extend_ms", st.extDurationMs, 0);
   SetIf(o, "delay_ms", st.waitMs, 0);
   SetIf(o, "fade_in_ms", st.fadeUpMs, 0);
   SetIf(o, "fade_out_ms", st.fadeDownMs, 0);
   if (st.blink != 0)
   {
      JsonValue b = JsonValue::MakeObject();
      b.Set("count", st.blink < 0 ? JsonValue::MakeString("endless") : JsonValue::MakeNumber(st.blink));
      b.Set("interval_ms", JsonValue::MakeNumber(st.blinkIntervalMs));
      SetIf(b, "pulse_width", st.blinkPulseWidth, 50);
      SetIf(b, "low", st.blinkLow, 0);
      SetIf(b, "nested_interval_ms", st.blinkIntervalMsNested, 0);
      if (st.blinkIntervalMsNested > 0)
         SetIf(b, "nested_pulse_width", st.blinkPulseWidthNested, 50);
      o.Set("blink", std::move(b));
   }
   if (st.invert)
      o.Set("invert", JsonValue::MakeBool(true));
   if (st.noBool)
      o.Set("analog", JsonValue::MakeBool(true));
   return o;
}

bool AreaEffectFromJson(const JsonValue& v, AreaEffect& out, std::string& error)
{
   static const std::vector<std::string> keys = { "id", "type", "trigger", "zones", "layer", "color", "color2", "area", "fill", "shape", "bitmap", "plasma", "shift", "flicker",
      "duration_ms", "min_duration_ms", "max_duration_ms", "extend_ms", "delay_ms", "fade_in_ms", "fade_out_ms", "blink", "invert", "analog" };
   for (const auto& [key, value] : v.Members())
      if (std::find(keys.begin(), keys.end(), key) == keys.end())
      {
         error = "unknown key '" + key + "' in an area effect";
         return false;
      }
   AreaEffect e;
   Setting& st = e.setting;
   st.isArea = true;
   e.id = v["id"].AsString("");

   // trigger
   const JsonValue& t = v["trigger"];
   if (t.IsString() && IEquals(Trim(t.AsString()), "always"))
      st.control = Setting::Control::FixedOn;
   else if (t.IsString())
   {
      st.trigger = ToUpper(Trim(t.AsString()));
      if (!ValidTriggerList(st.trigger, error))
         return false;
   }
   else if (t.IsObject() && t["condition"].IsString())
   {
      st.control = Setting::Control::Condition;
      st.condition = t["condition"].AsString();
   }
   else
   {
      error = "an area effect needs a trigger: \"S14|W45\", \"always\" or { \"condition\": \"W13=1 and L41=1\" }";
      return false;
   }

   // zone: one zone id
   const JsonValue& z = v["zones"];
   e.zone = z.IsString() ? z.AsString() : z.IsArray() && z.Size() == 1 ? z[0].AsString("") : std::string();
   if (e.zone.empty())
   {
      error = "an area effect needs one zone (\"zones\": \"pf_back\")";
      return false;
   }
   e.layer = v["layer"].AsInt(1);
   st.layer = e.layer;
   st.colorName = ToUpper(v["color"].AsString(""));
   st.colorName2 = ToUpper(v["color2"].AsString(""));

   const JsonValue& a = v["area"];
   if (!a.IsNull())
   {
      st.areaLeft = std::clamp(a["left"].AsInt(0), 0, 100);
      st.areaTop = std::clamp(a["top"].AsInt(0), 0, 100);
      st.areaWidth = std::clamp(a["width"].AsInt(100), 0, 100);
      st.areaHeight = std::clamp(a["height"].AsInt(100), 0, 100);
   }

   const std::string fill = ToLower(v["fill"].AsString("color"));
   if (fill == "shape")
   {
      st.shapeName = ToUpper(Trim(v["shape"].AsString("")));
      if (st.shapeName.empty())
      {
         error = "fill \"shape\" needs \"shape\": the name of a DOF shape";
         return false;
      }
   }
   else if (fill == "bitmap")
   {
      const JsonValue& b = v["bitmap"];
      st.isBitmap = true;
      e.bitmapFile = b["file"].AsString("");
      if (e.bitmapFile.empty())
      {
         error = "fill \"bitmap\" needs \"bitmap\": { \"file\": \"<picture>.png\", ... }";
         return false;
      }
      st.bitmapLeft = b["left"].AsInt(0);
      st.bitmapTop = b["top"].AsInt(0);
      st.bitmapWidth = b["width"].AsInt(-1);
      st.bitmapHeight = b["height"].AsInt(-1);
      st.bitmapFrame = b["frame"].AsInt(0);
      st.animStepCount = b["steps"].AsInt(0);
      st.animStepSize = b["step_size"].AsInt(1);
      st.animFrameMs = std::max(1, b["frame_ms"].AsInt(30));
      if (b.Has("direction") && !ParseLetter(b["direction"], { { "frames", 'F' }, { "right", 'R' }, { "down", 'D' } }, st.animDirection))
      {
         error = "bitmap direction must be \"frames\", \"right\" or \"down\"";
         return false;
      }
      if (b.Has("behaviour") && !ParseLetter(b["behaviour"], { { "loop", 'L' }, { "once", 'O' } }, st.animBehaviour))
      {
         error = "bitmap behaviour must be \"loop\" or \"once\"";
         return false;
      }
   }
   else if (fill == "plasma")
   {
      st.isPlasma = true;
      st.plasmaSpeed = v["plasma"]["speed"].AsInt(100);
      st.plasmaDensity = v["plasma"]["density"].AsInt(100);
   }
   else if (fill == "shift")
   {
      const JsonValue& s = v["shift"];
      st.hasAreaDirection = true;
      if (!ParseLetter(s["direction"], { { "left", 'L' }, { "right", 'R' }, { "up", 'U' }, { "down", 'D' } }, st.areaDirection))
      {
         error = "fill \"shift\" needs \"shift\": { \"direction\": \"left\" / \"right\" / \"up\" / \"down\", \"speed\": 100 }";
         return false;
      }
      st.areaSpeed = std::clamp(s["speed"].AsInt(100), 1, 100000);
      st.areaAcceleration = s["acceleration"].AsInt(0);
   }
   else if (fill == "flicker")
   {
      const JsonValue& f = v["flicker"];
      st.flickerDensity = std::max(1, f["density"].AsInt(20));
      st.flickerMinMs = f["min_ms"].AsInt(0);
      st.flickerMaxMs = f["max_ms"].AsInt(0);
      st.flickerFadeMs = f["fade_ms"].AsInt(0);
   }
   else if (fill != "color")
   {
      error = "fill must be \"color\", \"shift\", \"flicker\", \"plasma\", \"shape\" or \"bitmap\" (is '" + fill + "')";
      return false;
   }
   if (fill != "shape" && fill != "plasma" && fill != "bitmap" && st.colorName.empty())
   {
      error = "an area effect with fill \"" + fill + "\" needs a color";
      return false;
   }

   st.durationMs = v["duration_ms"].AsInt(-1);
   st.minDurationMs = std::max(0, v["min_duration_ms"].AsInt(0));
   st.maxDurationMs = std::max(0, v["max_duration_ms"].AsInt(0));
   st.extDurationMs = std::max(0, v["extend_ms"].AsInt(0));
   st.waitMs = std::max(0, v["delay_ms"].AsInt(0));
   st.fadeUpMs = std::max(0, v["fade_in_ms"].AsInt(0));
   st.fadeDownMs = std::max(0, v["fade_out_ms"].AsInt(0));
   const JsonValue& b = v["blink"];
   if (!b.IsNull())
   {
      st.blink = b["count"].IsString() ? -1 : std::max(1, b["count"].AsInt(1));
      st.blinkIntervalMs = std::max(1, b["interval_ms"].AsInt(1000));
      st.blinkPulseWidth = std::clamp(b["pulse_width"].AsInt(50), 1, 99);
      st.blinkLow = std::clamp(b["low"].AsInt(0), 0, 255);
      st.blinkIntervalMsNested = std::max(0, b["nested_interval_ms"].AsInt(0));
      st.blinkPulseWidthNested = std::clamp(b["nested_pulse_width"].AsInt(50), 1, 99);
   }
   st.invert = v["invert"].AsBool(false);
   st.noBool = v["analog"].AsBool(false);
   out = std::move(e);
   return true;
}

} // namespace teensyfx::dof

namespace teensyfx::dof {

std::string CleanTriggerList(const std::string& text, std::vector<std::string>& dropped)
{
   std::string out;
   for (const std::string& part : Split(text, '|'))
   {
      const std::string e = Trim(part);
      if (e.empty())
         continue;
      std::string error;
      if (ValidTriggerList(e, error))
         out += (out.empty() ? "" : "|") + e;
      else
         dropped.push_back(e);
   }
   return out;
}

} // namespace teensyfx::dof
