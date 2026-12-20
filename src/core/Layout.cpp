// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Layout.h"
#include "teensyfx/Log.h"
#include "teensyfx/Util.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace teensyfx {

// ---------------------------------------------------------------------------
// Color order

bool ParseColorOrder(std::string_view text, ColorOrder& out)
{
   const std::string s = ToLower(Trim(text));
   static const std::pair<const char*, ColorOrder> orders[] = { { "rgb", ColorOrder::RGB }, { "rbg", ColorOrder::RBG }, { "grb", ColorOrder::GRB },
      { "gbr", ColorOrder::GBR }, { "brg", ColorOrder::BRG }, { "bgr", ColorOrder::BGR } };
   for (const auto& [name, order] : orders)
      if (s == name)
      {
         out = order;
         return true;
      }
   return false;
}

const char* ColorOrderName(ColorOrder order)
{
   switch (order)
   {
   case ColorOrder::RGB: return "RGB";
   case ColorOrder::RBG: return "RBG";
   case ColorOrder::GRB: return "GRB";
   case ColorOrder::GBR: return "GBR";
   case ColorOrder::BRG: return "BRG";
   case ColorOrder::BGR: return "BGR";
   }
   return "RGB";
}

// ---------------------------------------------------------------------------
// Arrangement (DOF LedStripArrangement names)

static const char* DirName(Arrangement::Dir d)
{
   switch (d)
   {
   case Arrangement::LeftRight: return "LeftRight";
   case Arrangement::RightLeft: return "RightLeft";
   case Arrangement::TopDown: return "TopDown";
   case Arrangement::BottomUp: return "BottomUp";
   }
   return "LeftRight";
}

static bool IsHorizontal(Arrangement::Dir d) { return d == Arrangement::LeftRight || d == Arrangement::RightLeft; }

bool Arrangement::Parse(std::string_view text, Arrangement& out)
{
   std::string s = ToLower(Trim(text));
   Arrangement a;
   auto takeDir = [&s](Dir& d) -> bool
   {
      static const std::pair<const char*, Dir> dirs[] = { { "leftright", LeftRight }, { "rightleft", RightLeft }, { "topdown", TopDown }, { "bottomup", BottomUp } };
      for (const auto& [name, dir] : dirs)
         if (s.rfind(name, 0) == 0)
         {
            d = dir;
            s.erase(0, std::char_traits<char>::length(name));
            return true;
         }
      return false;
   };
   if (!takeDir(a.primary))
      return false;
   if (s.rfind("alternate", 0) == 0)
   {
      a.alternate = true;
      s.erase(0, 9);
   }
   if (!takeDir(a.secondary) || !s.empty() || IsHorizontal(a.primary) == IsHorizontal(a.secondary))
      return false;
   out = a;
   return true;
}

std::string Arrangement::ToString() const
{
   return std::string(DirName(primary)) + (alternate ? "Alternate" : "") + DirName(secondary);
}

int Arrangement::XYToLed(int x, int y, int w, int h) const
{
   // DOF LedStrip.BuildMappingTables, including its parity rules for serpentine layouts
   const bool odd = (x & 1) != 0;
   if (!alternate)
   {
      switch (primary)
      {
      case LeftRight: return (secondary == TopDown ? y : h - 1 - y) * w + x;
      case RightLeft: return (secondary == TopDown ? y : h - 1 - y) * w + (w - 1 - x);
      case TopDown: return (secondary == LeftRight ? x : w - 1 - x) * h + y;
      case BottomUp: return (secondary == LeftRight ? x : w - 1 - x) * h + (h - 1 - y);
      }
   }
   else
   {
      const int ry = h - 1 - y;
      switch (primary)
      {
      case LeftRight: return secondary == TopDown ? w * y + ((y & 1) == 0 ? x : w - 1 - x) : w * ry + ((ry & 1) == 0 ? x : w - 1 - x);
      case RightLeft: return secondary == TopDown ? w * y + ((y & 1) == 1 ? x : w - 1 - x) : w * ry + ((ry & 1) == 1 ? x : w - 1 - x);
      case TopDown: return secondary == LeftRight ? h * x + (!odd ? y : h - 1 - y) : h * (w - 1 - x) + (odd ? y : h - 1 - y);
      case BottomUp: return secondary == LeftRight ? h * x + (odd ? y : h - 1 - y) : h * (w - 1 - x) + (!odd ? y : h - 1 - y);
      }
   }
   return y * w + x;
}

void Arrangement::LedToXY(int i, int w, int h, int& x, int& y) const
{
   for (y = 0; y < h; y++)
      for (x = 0; x < w; x++)
         if (XYToLed(x, y, w, h) == i)
            return;
   x = y = 0;
}

// ---------------------------------------------------------------------------
// Zones

bool Zone::HasTag(std::string_view tag) const
{
   for (const std::string& t : tags)
      if (IEquals(t, tag))
         return true;
   return false;
}

static std::string MakeZoneId(const std::string& name)
{
   std::string id;
   for (char c : ToLower(name))
   {
      if (std::isalnum(static_cast<unsigned char>(c)))
         id += c;
      else if (!id.empty() && id.back() != '_')
         id += '_';
   }
   while (!id.empty() && id.back() == '_') id.pop_back();
   return id.empty() ? "zone" : id;
}

// Logical tags and a cabinet placement guessed from a zone's name and shape
static void GuessTagsAndPlacement(Zone& z, bool addTags = true)
{
   const std::string n = ToLower(z.name + " " + z.id);
   auto add = [&z, addTags](const char* t) { if (addTags && !z.HasTag(t)) z.tags.emplace_back(t); };
   add(z.IsMatrix() ? "matrix" : "strip");
   const bool left = n.find("left") != std::string::npos;
   const bool right = n.find("right") != std::string::npos;
   const bool back = n.find("back") != std::string::npos || n.find("rear") != std::string::npos;
   const bool under = n.find("under") != std::string::npos;
   if (under)
   {
      add("undercab");
      z.placement = { 0.f, 0.5f, 1.f, 0.5f };
   }
   else if (left && !z.IsMatrix())
   {
      add("left_rail"); add("rails"); add("left");
      z.placement = { 0.f, 1.f, 0.f, 0.f }; // top of the strip = back of the cabinet
   }
   else if (right && !z.IsMatrix())
   {
      add("right_rail"); add("rails"); add("right");
      z.placement = { 1.f, 1.f, 1.f, 0.f };
   }
   else if (back || z.IsMatrix())
   {
      add("backboard"); add("back");
      z.placement = { 0.f, 1.f, 1.f, 1.f }; // along the back of the playfield
   }
}

int CabinetLayout::FindZone(std::string_view idOrName) const
{
   for (size_t i = 0; i < zones.size(); i++)
      if (IEquals(zones[i].id, idOrName) || IEquals(zones[i].name, idOrName))
         return static_cast<int>(i);
   return -1;
}

std::vector<int> CabinetLayout::ResolveZones(const std::vector<std::string>& selectors, std::vector<std::string>* unknown) const
{
   std::set<int> result;
   if (selectors.empty())
      for (size_t i = 0; i < zones.size(); i++)
         result.insert(static_cast<int>(i));
   for (const std::string& sel : selectors)
   {
      bool found = false;
      for (size_t i = 0; i < zones.size(); i++)
      {
         const Zone& z = zones[i];
         if (IEquals(sel, "all") || (IEquals(sel, "matrix") && z.IsMatrix()) || (IEquals(sel, "strip") && !z.IsMatrix()) || IEquals(sel, z.id) || IEquals(sel, z.name)
            || z.HasTag(sel))
         {
            result.insert(static_cast<int>(i));
            found = true;
         }
      }
      if (!found && unknown)
         unknown->push_back(sel);
   }
   return { result.begin(), result.end() };
}

bool CabinetLayout::Finalize(std::string& error)
{
   m_pixels.clear();
   int totalLeds = 0;
   for (int len : outputLengths)
      totalLeds += std::max(0, len);
   std::set<std::string> ids;
   std::vector<int> owner(static_cast<size_t>(totalLeds), -1);
   for (size_t zi = 0; zi < zones.size(); zi++)
   {
      Zone& z = zones[zi];
      if (z.id.empty())
         z.id = MakeZoneId(z.name);
      if (z.name.empty())
         z.name = z.id;
      if (!ids.insert(ToLower(z.id)).second)
      {
         error = "duplicate zone id '" + z.id + "'";
         return false;
      }
      if (z.width < 1 || z.height < 1)
      {
         error = "zone '" + z.id + "' has an invalid size";
         return false;
      }
      z.pixelBase = static_cast<int>(m_pixels.size());
      const int count = z.PixelCount();
      // pixel order: y * width + x; the LED of each position follows DOF's numbering
      std::vector<PixelInfo> pixels(static_cast<size_t>(count));
      for (int pi = 0; pi < count; pi++)
      {
         const int x = pi % z.width, y = pi / z.width;
         const int led = z.arrangement.XYToLed(x, y, z.width, z.height);
         PixelInfo& p = pixels[static_cast<size_t>(pi)];
         p.zone = static_cast<uint16_t>(zi);
         p.px = static_cast<uint16_t>(x);
         p.py = static_cast<uint16_t>(y);
         p.u = z.width > 1 ? static_cast<float>(x) / static_cast<float>(z.width - 1) : 0.5f;
         p.v = z.height > 1 ? static_cast<float>(y) / static_cast<float>(z.height - 1) : 0.5f;
         p.x = z.placement.x0 + p.u * (z.placement.x1 - z.placement.x0);
         p.y = z.placement.y0 + p.v * (z.placement.y1 - z.placement.y0);
         // DOF style global LED number -> (output, offset)
         int g = z.firstLed - 1 + led;
         if (g < 0 || g >= totalLeds)
         {
            error = "zone '" + z.id + "' goes past the LEDs configured on the controller outputs (LED " + std::to_string(g + 1) + " of " + std::to_string(totalLeds) + ")";
            return false;
         }
         if (owner[static_cast<size_t>(g)] >= 0 && owner[static_cast<size_t>(g)] != static_cast<int>(zi))
            LogWarn("Layout: LED " + std::to_string(g + 1) + " belongs to zones '" + zones[static_cast<size_t>(owner[static_cast<size_t>(g)])].id + "' and '" + z.id + "'");
         owner[static_cast<size_t>(g)] = static_cast<int>(zi);
         int output = 0;
         while (g >= outputLengths[static_cast<size_t>(output)])
         {
            g -= outputLengths[static_cast<size_t>(output)];
            output++;
         }
         p.output = output;
         p.offset = g;
      }
      m_pixels.insert(m_pixels.end(), pixels.begin(), pixels.end());
   }
   return true;
}

// ---------------------------------------------------------------------------
// JSON

bool CabinetLayout::LoadFile(const std::string& path, std::string& error)
{
   JsonValue root;
   JsonError jerr;
   if (!ParseJsonFile(path, root, jerr))
   {
      error = path + ": " + jerr.ToString();
      return false;
   }
   if (!LoadJson(root, error))
   {
      error = path + ": " + error;
      return false;
   }
   return true;
}

bool CabinetLayout::LoadJson(const JsonValue& root, std::string& error)
{
   if (!root.IsObject())
   {
      error = "the layout must be a JSON object";
      return false;
   }
   *this = CabinetLayout();
   const JsonValue& ctrl = root["controller"];
   controllerType = ToLower(ctrl["type"].AsString("teensy"));
   if (controllerType != "teensy")
   {
      error = "unsupported controller type '" + controllerType + "' (supported: teensy)";
      return false;
   }
   port = ctrl["port"].AsString("");
   dtr = ctrl["dtr"].AsBool(false);
   const JsonValue& outs = ctrl["outputs"];
   if (!outs.IsArray() || outs.Size() == 0 || outs.Size() > 8)
   {
      error = "controller.outputs must list the LED count of each output (1 to 8 numbers)";
      return false;
   }
   for (size_t i = 0; i < outs.Size(); i++)
      outputLengths[i] = std::max(0, outs[i].AsInt());

   for (const JsonValue& jz : root["zones"].Items())
   {
      Zone z;
      z.id = jz["id"].AsString("");
      z.name = jz["name"].AsString("");
      for (const JsonValue& t : jz["tags"].Items())
         z.tags.push_back(t.AsString());
      const std::string type = ToLower(jz["type"].AsString("strip"));
      if (type == "matrix")
      {
         z.width = jz["width"].AsInt(0);
         z.height = jz["height"].AsInt(0);
      }
      else
      {
         // A strip is described by its LED count; DOF convention: 1 column x N rows
         const int count = jz["count"].AsInt(jz["height"].AsInt(0));
         z.width = 1;
         z.height = count;
      }
      z.firstLed = jz["first_led"].AsInt(1);
      const std::string arr = jz["arrangement"].AsString(type == "matrix" ? "LeftRightTopDown" : "TopDownLeftRight");
      if (!Arrangement::Parse(arr, z.arrangement))
      {
         error = "zone '" + z.id + "': unknown arrangement '" + arr + "'";
         return false;
      }
      const std::string co = jz["color_order"].AsString("RGB");
      if (!ParseColorOrder(co, z.colorOrder))
      {
         error = "zone '" + z.id + "': unknown color order '" + co + "'";
         return false;
      }
      z.brightness = std::clamp(jz["brightness"].AsFloat(1.f), 0.f, 1.f);
      if (z.id.empty())
         z.id = MakeZoneId(z.name);
      if (z.name.empty())
         z.name = z.id;
      // Default tags (only when none are given) and placement, overridden below when given
      GuessTagsAndPlacement(z, z.tags.empty());
      const JsonValue& pl = jz["placement"];
      if (pl.IsObject())
      {
         z.placement.x0 = pl["x0"].AsFloat(z.placement.x0);
         z.placement.y0 = pl["y0"].AsFloat(z.placement.y0);
         z.placement.x1 = pl["x1"].AsFloat(z.placement.x1);
         z.placement.y1 = pl["y1"].AsFloat(z.placement.y1);
      }
      zones.push_back(std::move(z));
   }
   if (zones.empty())
   {
      error = "the layout has no zones";
      return false;
   }
   if (!Finalize(error))
      return false;

   // "dof": { "config_dir": "...", "ledwiz": [ { "number": 30, "outputs": { "1": "pf_back", ... } } ] }
   const JsonValue& jd = root["dof"];
   if (jd.IsObject())
   {
      dof.configDir = jd["config_dir"].AsString("");
      for (const JsonValue& jl : jd["ledwiz"].Items())
      {
         DofLink::Device d;
         d.number = jl["number"].AsInt(0);
         for (const auto& [key, value] : jl["outputs"].Members())
         {
            const int output = std::atoi(key.c_str());
            const std::string zone = value.AsString("");
            if (output < 1 || zone.empty())
               continue;
            if (FindZone(zone) < 0)
            {
               error = "dof: LedWiz " + std::to_string(d.number) + " output " + key + " refers to unknown zone '" + zone + "'";
               return false;
            }
            d.outputs[output] = zone;
         }
         if (d.number > 0 && !d.outputs.empty())
            dof.devices.push_back(std::move(d));
      }
   }

   packsFolder = root["packs_folder"].AsString("");

   // "corrections": [ { "output": 1, "leds": "1-128", "gain": 1.6, "rgb": [1, 1.1, 1.2] } ]
   for (const JsonValue& jc : root["corrections"].Items())
   {
      LedCorrection c;
      c.output = jc["output"].AsInt(0) - 1;
      if (c.output < 0 || c.output >= 8 || outputLengths[static_cast<size_t>(c.output)] <= 0)
      {
         error = "corrections: output must be an output with LEDs (1-8)";
         return false;
      }
      const std::string leds = Trim(jc["leds"].AsString(""));
      const size_t dash = leds.find('-');
      const int a = std::atoi(leds.substr(0, dash).c_str());
      const int b = dash == std::string::npos ? a : std::atoi(leds.substr(dash + 1).c_str());
      if (leds.empty() || a < 1 || b < a)
      {
         error = "corrections: leds must be a range of LED numbers on the output, like \"1-128\" (got \"" + leds + "\")";
         return false;
      }
      c.first = a - 1;
      c.last = b - 1;
      c.gain = std::clamp(static_cast<float>(jc["gain"].AsNumber(1.0)), 0.f, 16.f);
      const JsonValue& rgb = jc["rgb"];
      if (rgb.IsArray() && rgb.Size() == 3)
         c.rgb = Color(static_cast<float>(rgb[0].AsNumber(1.0)), static_cast<float>(rgb[1].AsNumber(1.0)), static_cast<float>(rgb[2].AsNumber(1.0)));
      corrections.push_back(c);
   }
   return true;
}

static std::string JsonEscape(const std::string& s)
{
   std::string o;
   for (char c : s)
   {
      if (c == '"' || c == '\\') { o += '\\'; o += c; }
      else if (c == '\n') o += "\\n";
      else o += c;
   }
   return o;
}

std::string CabinetLayout::ToJson() const
{
   std::ostringstream o;
   auto num = [](float f)
   {
      std::ostringstream s;
      s << f;
      return s.str();
   };
   o << "{\n";
   o << "  \"$schema\": \"https://raw.githubusercontent.com/llyrric/vpxpluginteensyleds/main/schema/cabinet_layout.schema.json\",\n";
   o << "  \"controller\": {\n";
   o << "    \"type\": \"" << controllerType << "\",\n";
   o << "    \"port\": \"" << JsonEscape(port) << "\",\n";
   int lastUsed = 0;
   for (int i = 0; i < 8; i++)
      if (outputLengths[static_cast<size_t>(i)] > 0)
         lastUsed = i + 1;
   o << "    \"outputs\": [";
   for (int i = 0; i < std::max(1, lastUsed); i++)
      o << (i ? ", " : "") << outputLengths[static_cast<size_t>(i)];
   o << "]\n  },\n";
   o << "  \"zones\": [\n";
   for (size_t i = 0; i < zones.size(); i++)
   {
      const Zone& z = zones[i];
      o << "    {\n";
      o << "      \"id\": \"" << JsonEscape(z.id) << "\",\n";
      o << "      \"name\": \"" << JsonEscape(z.name) << "\",\n";
      o << "      \"tags\": [";
      for (size_t t = 0; t < z.tags.size(); t++)
         o << (t ? ", " : "") << "\"" << JsonEscape(z.tags[t]) << "\"";
      o << "],\n";
      if (z.IsMatrix())
         o << "      \"type\": \"matrix\",\n      \"width\": " << z.width << ",\n      \"height\": " << z.height << ",\n";
      else
         o << "      \"type\": \"strip\",\n      \"count\": " << z.PixelCount() << ",\n";
      o << "      \"first_led\": " << z.firstLed << ",\n";
      o << "      \"arrangement\": \"" << z.arrangement.ToString() << "\",\n";
      o << "      \"color_order\": \"" << ColorOrderName(z.colorOrder) << "\",\n";
      o << "      \"brightness\": " << num(z.brightness) << ",\n";
      o << "      \"placement\": { \"x0\": " << num(z.placement.x0) << ", \"y0\": " << num(z.placement.y0) << ", \"x1\": " << num(z.placement.x1) << ", \"y1\": " << num(z.placement.y1) << " }\n";
      o << "    }" << (i + 1 < zones.size() ? "," : "") << "\n";
   }
   o << "  ]";
   if (!dof.Empty())
   {
      o << ",\n  \"dof\": {\n";
      o << "    \"config_dir\": \"" << JsonEscape(dof.configDir) << "\",\n";
      o << "    \"ledwiz\": [\n";
      for (size_t i = 0; i < dof.devices.size(); i++)
      {
         const auto& d = dof.devices[i];
         o << "      { \"number\": " << d.number << ", \"outputs\": { ";
         size_t k = 0;
         for (const auto& [output, zone] : d.outputs)
            o << (k++ ? ", " : "") << "\"" << output << "\": \"" << JsonEscape(zone) << "\"";
         o << " } }" << (i + 1 < dof.devices.size() ? "," : "") << "\n";
      }
      o << "    ]\n  }";
   }
   o << "\n}\n";
   return o.str();
}

// ---------------------------------------------------------------------------
// DOF Cabinet.xml import (simple tag scanner, Cabinet.xml is flat and machine generated)

namespace {

struct XmlBlock
{
   std::map<std::string, std::string> fields; // child tag (lower case) -> text
};

std::vector<XmlBlock> FindBlocks(const std::string& xml, const std::string& tag)
{
   std::vector<XmlBlock> blocks;
   const std::string open = "<" + tag + ">", close = "</" + tag + ">";
   size_t pos = 0;
   while ((pos = xml.find(open, pos)) != std::string::npos)
   {
      const size_t end = xml.find(close, pos);
      if (end == std::string::npos)
         break;
      const std::string body = xml.substr(pos + open.size(), end - pos - open.size());
      XmlBlock b;
      size_t p = 0;
      while ((p = body.find('<', p)) != std::string::npos)
      {
         const size_t gt = body.find('>', p);
         if (gt == std::string::npos) break;
         std::string name = body.substr(p + 1, gt - p - 1);
         if (name.empty() || name[0] == '/' || name[0] == '!' || name.back() == '/') { p = gt + 1; continue; }
         const size_t closeTag = body.find("</" + name + ">", gt);
         if (closeTag == std::string::npos) { p = gt + 1; continue; }
         b.fields[ToLower(name)] = Trim(body.substr(gt + 1, closeTag - gt - 1));
         p = closeTag + name.size() + 3;
      }
      blocks.push_back(std::move(b));
      pos = end + close.size();
   }
   return blocks;
}

int ToInt(const std::map<std::string, std::string>& f, const char* key, int def)
{
   const auto it = f.find(key);
   if (it == f.end()) return def;
   try { return std::stoi(it->second); } catch (...) { return def; }
}

std::string Field(const std::map<std::string, std::string>& f, const char* key, const char* def = "")
{
   const auto it = f.find(key);
   return it == f.end() ? def : it->second;
}

} // namespace

bool CabinetLayout::ImportDofCabinet(const std::string& cabinetXmlPath, CabinetLayout& out, std::string& error)
{
   std::ifstream f(PathFromUtf8(cabinetXmlPath), std::ios::binary);
   if (!f)
   {
      error = "cannot open " + cabinetXmlPath;
      return false;
   }
   std::stringstream ss;
   ss << f.rdbuf();
   const std::string xml = ss.str();

   const std::vector<XmlBlock> teensies = FindBlocks(xml, "TeensyStripController");
   if (teensies.empty())
   {
      error = "no TeensyStripController in " + cabinetXmlPath;
      return false;
   }
   const XmlBlock& t = teensies.front();
   const std::string ctrlName = Field(t.fields, "name", "TeensyStripController");
   CabinetLayout layout;
   layout.port = Field(t.fields, "comportname");
   layout.dtr = ToLower(Field(t.fields, "comportdtrenable")) == "true";
   for (int i = 0; i < 8; i++)
      layout.outputLengths[static_cast<size_t>(i)] = ToInt(t.fields, ("numberofledsstrip" + std::to_string(i + 1)).c_str(), 0);
   if (ToInt(t.fields, "numberofledsstrip9", 0) > 0 || ToInt(t.fields, "numberofledsstrip10", 0) > 0)
      LogWarn("DOF import: outputs 9 and 10 are configured but a Teensy has only 8 outputs, they are ignored");

   for (const XmlBlock& b : FindBlocks(xml, "LedStrip"))
   {
      if (!IEquals(Field(b.fields, "outputcontrollername"), ctrlName))
         continue;
      Zone z;
      z.name = Field(b.fields, "name");
      z.id = MakeZoneId(z.name);
      z.width = ToInt(b.fields, "width", 1);
      z.height = ToInt(b.fields, "height", 1);
      z.firstLed = ToInt(b.fields, "firstlednumber", 1);
      if (!Arrangement::Parse(Field(b.fields, "ledstriparrangement", "LeftRightTopDown"), z.arrangement))
         LogWarn("DOF import: unknown arrangement '" + Field(b.fields, "ledstriparrangement") + "' for " + z.name + ", using LeftRightTopDown");
      if (!ParseColorOrder(Field(b.fields, "colororder", "RGB"), z.colorOrder))
         LogWarn("DOF import: unknown color order for " + z.name + ", using RGB");
      // DOF brightness is a 0..100 percentage
      if (b.fields.count("brightness"))
         z.brightness = std::clamp(ToInt(b.fields, "brightness", 100) / 100.f, 0.f, 1.f);
      // DOF "Linear0To<N>" fading curves cap the output at N/255: often a power supply limit, so keep it
      const std::string curve = ToLower(Field(b.fields, "fadingcurvename"));
      if (curve.rfind("linear0to", 0) == 0)
      {
         try
         {
            z.brightness *= std::clamp(std::stoi(curve.substr(9)), 1, 255) / 255.f;
         }
         catch (...) { }
      }
      else if (!curve.empty() && curve != "linear")
         LogWarn("DOF import: fading curve '" + Field(b.fields, "fadingcurvename") + "' of " + z.name + " is not converted (only Linear and Linear0To<N> are), check the zone brightness");
      GuessTagsAndPlacement(z);
      layout.zones.push_back(std::move(z));
   }
   if (layout.zones.empty())
   {
      error = "no LedStrip toys use " + ctrlName + " in " + cabinetXmlPath;
      return false;
   }
   if (!layout.Finalize(error))
      return false;

   // LedWiz equivalents: which config column (output) drives which toy
   for (const XmlBlock& b : FindBlocks(xml, "LedWizEquivalent"))
   {
      DofLink::Device d;
      d.number = ToInt(b.fields, "ledwiznumber", 0);
      for (const XmlBlock& o : FindBlocks(Field(b.fields, "outputs"), "LedWizEquivalentOutput"))
      {
         const int zi = layout.FindZone(Field(o.fields, "outputname"));
         const int nr = ToInt(o.fields, "ledwizequivalentoutputnumber", 0);
         if (zi >= 0 && nr > 0)
            d.outputs[nr] = layout.zones[static_cast<size_t>(zi)].id;
      }
      if (d.number > 0 && !d.outputs.empty())
         layout.dof.devices.push_back(std::move(d));
   }
   if (!layout.dof.Empty())
   {
      // Table configs folder: libdof / DOF GlobalConfig IniFilesPath if found next to the cabinet file, else that folder
      const std::filesystem::path dir = PathFromUtf8(cabinetXmlPath).parent_path();
      layout.dof.configDir = PathToUtf8(dir);
      std::error_code ec;
      for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
      {
         const std::string name = ToLower(PathToUtf8(entry.path().filename()));
         if (name.rfind("globalconfig", 0) != 0 || entry.path().extension() != ".xml")
            continue;
         std::ifstream g(entry.path(), std::ios::binary);
         std::stringstream gs;
         gs << g.rdbuf();
         const std::string gx = gs.str();
         const size_t a = gx.find("<IniFilesPath>"), e = gx.find("</IniFilesPath>");
         if (a != std::string::npos && e != std::string::npos && e > a)
         {
            const std::string p = Trim(gx.substr(a + 14, e - a - 14));
            if (!p.empty())
               layout.dof.configDir = p;
         }
         break;
      }
   }
   out = std::move(layout);
   return true;
}

} // namespace teensyfx
