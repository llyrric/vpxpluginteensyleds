// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/DofLoader.h"
#include "teensyfx/Util.h"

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

LegacyResult ConfigCache::Build(const DofLink& link, const CabinetLayout& layout, const std::string& rom, const std::string& tableName)
{
   std::lock_guard lock(m_mutex);
   LegacyResult result;
   if (link.Empty())
      return result;
   const std::filesystem::path dir = PathFromUtf8(link.configDir);

   std::string name = rom;
   if (name.empty() && !tableName.empty())
   {
      std::string error;
      auto mappings = Get<TableMappings>(dir / "tablemappings.xml", error);
      if (mappings)
         name = mappings->Find(tableName);
      if (name.empty())
         name = tableName;
      else
         result.info.push_back("table '" + tableName + "' maps to '" + name + "' (tablemappings.xml)");
   }
   result.configName = name;
   if (name.empty())
      return result;

   std::string shapeError;
   auto shapes = Get<ShapeLibrary>(dir / "DirectOutputShapes.xml", shapeError);

   auto runtime = std::make_shared<Runtime>();
   for (const DofLink::Device& dev : link.devices)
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
         result.info.push_back("LedWiz " + std::to_string(dev.number) + ": " + error);
         continue;
      }
      int level = 0;
      const std::string* line = ini->FindLine(name, level);
      if (!line)
      {
         result.info.push_back(PathToUtf8(iniPath.filename()) + " (version " + ini->Version() + "): no config for '" + name + "'");
         continue;
      }
      TableConfig table;
      if (!ini->ParseTable(*line, table))
      {
         result.info.push_back(PathToUtf8(iniPath.filename()) + ": the line of '" + name + "' can't be read");
         continue;
      }
      if (!shapes && !shapeError.empty())
         result.report.warnings.push_back(shapeError);
      const int before = result.report.effects;
      runtime->Add(dev.number, table, *ini, toys, shapes.get(), dir, result.report);
      result.info.push_back(PathToUtf8(iniPath.filename()) + " (version " + ini->Version() + "): '" + table.romName + "'" + (level > 1 ? " (prefix match)" : "") + ", "
         + std::to_string(result.report.effects - before) + " effects");
   }
   if (runtime->EffectCount() > 0)
      result.runtime = std::move(runtime);
   return result;
}

} // namespace teensyfx::dof
