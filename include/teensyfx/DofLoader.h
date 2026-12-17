// SPDX-License-Identifier: GPL-3.0-or-later
// Builds the layer 0 DOF runtime of a table from the user's DOF config folder, with the files cached between games.
#pragma once

#include "teensyfx/DofConfig.h"
#include "teensyfx/DofEngine.h"
#include "teensyfx/Layout.h"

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

class ConfigCache
{
public:
   // rom: the PinMAME rom (may be empty); tableName: the table file name without extension,
   // looked up in tablemappings.xml when there is no rom
   LegacyResult Build(const DofLink& link, const CabinetLayout& layout, const std::string& rom, const std::string& tableName);

private:
   struct Cached
   {
      std::filesystem::file_time_type time {};
      std::shared_ptr<const void> data;
      std::string error;
   };
   template <class T> std::shared_ptr<const T> Get(const std::filesystem::path& path, std::string& error);

   std::mutex m_mutex;
   std::map<std::filesystem::path, Cached> m_files;
};

} // namespace teensyfx::dof
