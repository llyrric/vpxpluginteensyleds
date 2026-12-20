// SPDX-License-Identifier: GPL-3.0-or-later
// Builds the layer 0 DOF runtime of a table from the user's DOF config folder, with the files cached between games.
#pragma once

#include "teensyfx/DofConfig.h"
#include "teensyfx/DofEngine.h"
#include "teensyfx/Json.h"
#include "teensyfx/Layout.h"
#include "teensyfx/LedFx.h"

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace teensyfx::dof {

struct LegacyResult
{
   std::shared_ptr<Runtime> runtime;   // null when the table has no effects on the layout's toys
   std::string configName;             // the name the table was looked up with (rom or mapped table name)
   std::vector<std::string> info;      // what was loaded, for the log
   BuildReport report;
};

// A table's DOF config line written as a TeensyFX file
struct ConvertResult
{
   JsonValue pack;                     // the file's content
   std::string configName;             // the name the table was looked up with
   std::string romName;                // the config line's name (the file matches it)
   int effects = 0;
   std::vector<std::string> notes;     // settings left out, and why
};

class ConfigCache
{
public:
   // rom: the PinMAME rom (may be empty); tableName: the table file name without extension,
   // looked up in tablemappings.xml when there is no rom
   // pack: the table's TeensyFX file (null = none): its "area" effects are added, and the DOF config line only
   // when the file keeps it ("legacy": { "enabled": true })
   LegacyResult Build(const DofLink& link, const CabinetLayout& layout, const std::string& rom, const std::string& tableName, const LedFxPack* pack = nullptr);
   // The DOF config name of a table: its rom, else its tablemappings.xml entry, else its file name
   std::string ConfigName(const DofLink& link, const std::string& rom, const std::string& tableName, std::string* how = nullptr);
   bool Convert(const DofLink& link, const CabinetLayout& layout, const std::string& rom, const std::string& tableName, ConvertResult& out, std::string& error);

private:
   struct Cached
   {
      std::filesystem::file_time_type time {};
      std::shared_ptr<const void> data;
      std::string error;
   };
   template <class T> std::shared_ptr<const T> Get(const std::filesystem::path& path, std::string& error);
   std::string ConfigNameLocked(const DofLink& link, const std::string& rom, const std::string& tableName, std::string* how);
   // The parsed config line of each LedWiz equivalent of the layout (skipped ones explained in info)
   struct DeviceLine { const DofLink::Device* device; std::shared_ptr<const IniFile> ini; std::filesystem::path iniPath; TableConfig table; int level = 0; };
   std::vector<DeviceLine> Lines(const DofLink& link, const std::string& name, std::vector<std::string>& info);

   std::mutex m_mutex;
   std::map<std::filesystem::path, Cached> m_files;
};

} // namespace teensyfx::dof
