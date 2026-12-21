// SPDX-License-Identifier: GPL-3.0-or-later
// Community pack downloads: reads the pack index (packs/manifest.json of the TeensyFX repository) and keeps
// a local cache folder in step with it: new packs and new versions are downloaded, packs no longer listed
// are removed. Packs are only saved when they parse as valid .ledfx packs.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace teensyfx {

inline constexpr const char* kDefaultPacksUrl = "https://raw.githubusercontent.com/llyrric/vpxpluginteensyleds/main/packs/manifest.json";

struct PackUpdateOptions
{
   std::string manifestUrl = kDefaultPacksUrl; // https:// URL, or a local file path (testing)
   std::filesystem::path cacheDir;
   bool force = false;   // check even if the last check is recent
   int minHours = 24;    // time between checks
   const std::atomic<bool>* cancel = nullptr; // set to stop between two downloads (VPX closing); the rest is fetched next time
};

struct PackUpdateResult
{
   bool ok = false;
   bool skipped = false; // checked recently, nothing done
   std::string error;
   int downloaded = 0, updated = 0, unchanged = 0, removed = 0, failed = 0;
   std::vector<std::string> messages;
   [[nodiscard]] std::string Summary() const;
};

PackUpdateResult UpdatePacks(const PackUpdateOptions& options);

// Cached packs as recorded by the last update: id, version, file
struct CachedPack
{
   std::string id, version, file;
};
std::vector<CachedPack> ListCachedPacks(const std::filesystem::path& cacheDir, int64_t* lastCheck = nullptr);

// Fetches a https:// URL (Windows only) or reads a local file. maxBytes caps the size.
bool FetchText(const std::string& urlOrPath, std::string& body, std::string& error, size_t maxBytes);

} // namespace teensyfx
