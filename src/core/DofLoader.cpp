// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/DofLoader.h"
#include "teensyfx/DofConvert.h"
#include "teensyfx/Util.h"

#include <algorithm>
#include <cstdio>

namespace teensyfx::dof {

template <class T> std::shared_ptr<const T> ConfigCache::Get(const std::filesystem::path& path, std::string& error)
{
   std::error_code ec;
   if (!std::filesystem::exists(path, ec))
   {
      error = PathToUtf8(path) + " not found";
      return nullptr;
   }
   const auto time = std::filesystem::last_write_time(path, ec);
   auto it = m_files.find(path);
   if (it == m_files.end() || it->second.time != time)
   {
      Cached c;
      c.time = time;
      auto obj = std::make_shared<T>();
      if (obj->Load(path, c.error))
         c.data = obj;
      it = m_files.insert_or_assign(path, std::move(c)).first;
   }
   error = it->second.error;
   return std::static_pointer_cast<const T>(it->second.data);
}

std::string ConfigCache::ConfigNameLocked(const DofLink& link, const std::string& rom, const std::string& tableName, std::string* how)
{
   if (!rom.empty() || tableName.empty())
      return rom;
   std::string name;
   if (!link.Empty())
   {
      std::string error;
      auto mappings = Get<TableMappings>(PathFromUtf8(link.configDir) / "tablemappings.xml", error);
      if (mappings)
         name = mappings->Find(tableName);
   }
   if (name.empty())
      return tableName;
   if (how)
      *how = "table '" + tableName + "' maps to '" + name + "' (tablemappings.xml)";
   return name;
}

std::string ConfigCache::ConfigName(const DofLink& link, const std::string& rom, const std::string& tableName, std::string* how)
{
   std::lock_guard lock(m_mutex);
   return ConfigNameLocked(link, rom, tableName, how);
}

std::vector<ConfigCache::DeviceLine> ConfigCache::Lines(const DofLink& link, const std::string& name, std::vector<std::string>& info)
{
   std::vector<DeviceLine> lines;
   const std::filesystem::path dir = PathFromUtf8(link.configDir);
   for (const DofLink::Device& dev : link.devices)
   {
      std::string error;
      std::filesystem::path iniPath = dir / ("directoutputconfig" + std::to_string(dev.number) + ".ini");
      auto ini = Get<IniFile>(iniPath, error);
      if (!ini && dev.number == 1)
      {
         iniPath = dir / "directoutputconfig.ini";
         ini = Get<IniFile>(iniPath, error);
      }
      if (!ini)
      {
         info.push_back("LedWiz " + std::to_string(dev.number) + ": " + error);
         continue;
      }
      int level = 0;
      const std::string* line = ini->FindLine(name, level);
      if (!line)
      {
         info.push_back(PathToUtf8(iniPath.filename()) + " (version " + ini->Version() + "): no config for '" + name + "'");
         continue;
      }
      DeviceLine d { &dev, ini, iniPath, {}, level };
      if (!ini->ParseTable(*line, d.table))
      {
         info.push_back(PathToUtf8(iniPath.filename()) + ": the line of '" + name + "' can't be read");
         continue;
      }
      lines.push_back(std::move(d));
   }
   return lines;
}

static std::vector<ToyBinding> DeviceToys(const DofLink::Device& dev, const CabinetLayout& layout)
{
   std::vector<ToyBinding> toys;
   for (const auto& [output, zoneId] : dev.outputs)
   {
      const int zi = layout.FindZone(zoneId);
      if (zi < 0)
         continue;
      const Zone& z = layout.zones[static_cast<size_t>(zi)];
      toys.push_back({ dev.number, output, z.id, z.width, z.height });
   }
   return toys;
}

LegacyResult ConfigCache::Build(const DofLink& link, const CabinetLayout& layout, const std::string& rom, const std::string& tableName, const LedFxPack* pack)
{
   std::lock_guard lock(m_mutex);
   LegacyResult result;
   const bool useIni = !pack || pack->legacy.enabled;
   const std::filesystem::path dir = PathFromUtf8(link.configDir);
   std::string shapeError;
   auto shapes = link.Empty() ? nullptr : Get<ShapeLibrary>(dir / "DirectOutputShapes.xml", shapeError);
   auto runtime = std::make_shared<Runtime>();

   // the table's DOF config line
   if (useIni && !link.Empty())
   {
      std::string how;
      const std::string name = ConfigNameLocked(link, rom, tableName, &how);
      result.configName = name;
      if (!how.empty())
         result.info.push_back(how);
      if (!name.empty())
         for (DeviceLine& d : Lines(link, name, result.info))
         {
            if (!shapes && !shapeError.empty())
               result.report.warnings.push_back(shapeError);
            const int before = result.report.effects;
            runtime->Add(d.device->number, d.table, *d.ini, DeviceToys(*d.device, layout), shapes.get(), dir, result.report);
            result.info.push_back(PathToUtf8(d.iniPath.filename()) + " (version " + d.ini->Version() + "): '" + d.table.romName + "'" + (d.level > 1 ? " (prefix match)" : "")
               + ", " + std::to_string(result.report.effects - before) + " effects");
         }
   }

   // the "area" effects of the table's TeensyFX file
   if (pack && !pack->areaEffects.empty())
   {
      if (result.configName.empty())
         result.configName = pack->name;
      const std::filesystem::path packDir = PathFromUtf8(pack->sourcePath).parent_path();
      const auto resolveColor = [](const std::string& name, Rgba8& c) {
         if (ResolveDofColor(name, nullptr, c))
            return true;
         const auto color = Color::Parse(ToLower(name));
         if (!color)
            return false;
         c = { static_cast<uint8_t>(std::clamp(color->r, 0.f, 1.f) * 255.f + 0.5f), static_cast<uint8_t>(std::clamp(color->g, 0.f, 1.f) * 255.f + 0.5f),
            static_cast<uint8_t>(std::clamp(color->b, 0.f, 1.f) * 255.f + 0.5f), 255 };
         return true;
      };
      const int before = result.report.effects;
      int index = 0;
      for (const JsonValue& v : pack->areaEffects)
      {
         index++;
         AreaEffect e;
         std::string error;
         const std::string label = "area effect " + std::to_string(index) + (v["id"].IsString() ? " (" + v["id"].AsString() + ")" : "");
         if (!AreaEffectFromJson(v, e, error))
         {
            result.report.skipped++;
            result.report.warnings.push_back(label + ": " + error);
            continue;
         }
         const int zi = layout.FindZone(e.zone);
         if (zi < 0)
         {
            result.report.skipped++;
            result.report.warnings.push_back(label + ": no zone '" + e.zone + "' in the layout");
            continue;
         }
         const Zone& z = layout.zones[static_cast<size_t>(zi)];
         std::filesystem::path bitmap;
         if (!e.bitmapFile.empty())
         {
            std::error_code ec;
            for (const auto& base : { packDir, dir })
               if (!base.empty() && std::filesystem::exists(base / PathFromUtf8(e.bitmapFile), ec))
               {
                  bitmap = base / PathFromUtf8(e.bitmapFile);
                  break;
               }
         }
         runtime->AddSetting({ 0, 0, z.id, z.width, z.height }, e.setting, e.layer, resolveColor, shapes.get(), bitmap, e.bitmapFile, result.report, label);
      }
      result.info.push_back("TeensyFX file '" + pack->name + "': " + std::to_string(result.report.effects - before) + " area effects"
         + (useIni ? " (on top of the DOF config)" : ""));
   }
   if (runtime->EffectCount() > 0)
      result.runtime = std::move(runtime);
   return result;
}

static std::string Hex(Rgba8 c)
{
   char b[12];
   if (c.a == 255)
      std::snprintf(b, sizeof(b), "#%02x%02x%02x", c.r, c.g, c.b);
   else
      std::snprintf(b, sizeof(b), "#%02x%02x%02x%02x", c.r, c.g, c.b, c.a);
   return b;
}

bool ConfigCache::Convert(const DofLink& link, const CabinetLayout& layout, const std::string& rom, const std::string& tableName, ConvertResult& out, std::string& error)
{
   std::lock_guard lock(m_mutex);
   out = {};
   if (link.Empty())
   {
      error = "the layout has no \"dof\" section (run teensyfx-cli import-dof first)";
      return false;
   }
   const std::filesystem::path dir = PathFromUtf8(link.configDir);
   out.configName = ConfigNameLocked(link, rom, tableName, nullptr);
   std::vector<std::string> info;
   std::vector<DeviceLine> lines = Lines(link, out.configName, info);
   if (lines.empty())
   {
      error = "no DOF config for '" + out.configName + "'" + (info.empty() ? "" : ": " + info.front());
      return false;
   }
   JsonValue effects = JsonValue::MakeArray();
   std::string iniNames;
   for (const DeviceLine& d : lines)
   {
      out.romName = d.table.romName;
      iniNames += (iniNames.empty() ? "" : ", ") + PathToUtf8(d.iniPath.filename()) + " version " + d.ini->Version();
      const std::vector<ToyBinding> toys = DeviceToys(*d.device, layout);
      for (const Column& col : d.table.columns)
      {
         const ToyBinding* binding = nullptr;
         for (const ToyBinding& b : toys)
            if (b.output == col.firstOutput)
               binding = &b;
         if (!binding || col.settings.empty())
            continue;
         if (!col.IsArea())
         {
            out.notes.push_back(binding->toyName + ": " + std::to_string(col.settings.size()) + " settings without an area, DOF ignores them on LED strips");
            continue;
         }
         int n = 0;
         for (const Setting& st : col.settings)
         {
            n++;
            if (st.control == Setting::Control::FixedOff)
            {
               out.notes.push_back(binding->toyName + " setting " + std::to_string(n) + ": OFF, left out");
               continue;
            }
            AreaEffect e;
            e.id = binding->toyName + " " + std::to_string(n);
            e.zone = binding->toyName;
            e.layer = st.layer != -1 ? st.layer : n;
            e.setting = st;
            if (st.control == Setting::Control::Controlled)
            {
               std::vector<std::string> dropped;
               e.setting.trigger = CleanTriggerList(st.trigger, dropped);
               for (const std::string& bad : dropped)
                  out.notes.push_back(e.id + ": trigger '" + bad + "' is no table element, left out");
               if (e.setting.trigger.empty())
                  continue;
            }
            Rgba8 c;
            const bool needsColor = st.shapeName.empty() && !st.isBitmap && !st.isPlasma;
            if (!st.colorName.empty() && (d.ini->FindColor(st.colorName, c) || ResolveDofColor(st.colorName, nullptr, c)))
               e.setting.colorName = Hex(c);
            else if (needsColor)
            {
               // DOF skips these too
               out.notes.push_back(e.id + ": " + (st.colorName.empty() ? "no color" : "unknown color '" + st.colorName + "'") + ", left out (DOF skips it too)");
               continue;
            }
            else if (!st.colorName.empty())
            {
               out.notes.push_back(e.id + ": unknown color '" + st.colorName + "', left out of the effect");
               e.setting.colorName.clear();
            }
            if (!st.colorName2.empty())
            {
               if (d.ini->FindColor(st.colorName2, c) || ResolveDofColor(st.colorName2, nullptr, c))
                  e.setting.colorName2 = Hex(c);
               else
                  e.setting.colorName2.clear(); // DOF uses its default plasma color then
            }
            if (st.isBitmap && st.shapeName.empty())
            {
               const auto file = FindRomBitmap(dir, d.table.romName);
               e.bitmapFile = file.empty() ? d.table.romName + ".png" : PathToUtf8(file.filename());
            }
            effects.Push(AreaEffectToJson(e));
            out.effects++;
         }
      }
   }

   if (out.effects == 0)
   {
      error = "the DOF config of '" + out.configName + "' has no effects on the TeensyFX zones, no file written";
      return false;
   }
   JsonValue p = JsonValue::MakeObject();
   p.Set("$schema", JsonValue::MakeString("https://raw.githubusercontent.com/llyrric/vpxpluginteensyleds/main/schema/ledfx.schema.json"));
   p.Set("format", JsonValue::MakeString("ledfx"));
   p.Set("format_version", JsonValue::MakeNumber(1));
   p.Set("name", JsonValue::MakeString(out.romName + " (from DOF)"));
   p.Set("author", JsonValue::MakeString("teensyfx-cli convert"));
   p.Set("version", JsonValue::MakeString("1"));
   p.Set("description", JsonValue::MakeString("Made from the DOF config (" + iniNames + "). Each \"area\" effect is one DOF setting and runs like DOF; "
      "edit, remove or replace them, and add TeensyFX effects."));
   JsonValue match = JsonValue::MakeObject();
   JsonValue roms = JsonValue::MakeArray();
   roms.Push(JsonValue::MakeString(out.romName));
   match.Set("roms", std::move(roms));
   if (!tableName.empty() && rom.empty())
   {
      JsonValue tables = JsonValue::MakeArray();
      tables.Push(JsonValue::MakeString(tableName));
      match.Set("tables", std::move(tables));
   }
   p.Set("match", std::move(match));
   JsonValue legacy = JsonValue::MakeObject();
   legacy.Set("enabled", JsonValue::MakeBool(false));
   p.Set("legacy", std::move(legacy));
   p.Set("effects", std::move(effects));
   out.pack = std::move(p);
   return true;
}

} // namespace teensyfx::dof
