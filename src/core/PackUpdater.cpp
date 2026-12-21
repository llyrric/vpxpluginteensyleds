// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/PackUpdater.h"
#include "teensyfx/Json.h"
#include "teensyfx/LedFx.h"
#include "teensyfx/Util.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#endif

namespace teensyfx {

namespace {

constexpr size_t kMaxManifest = 512 * 1024;
constexpr size_t kMaxPack = 1024 * 1024;
constexpr const char* kIndexFile = "index.json";

bool IsHttps(const std::string& s) { return s.rfind("https://", 0) == 0; }

#ifdef _WIN32
std::wstring Wide(const std::string& s)
{
   const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
   std::wstring w(static_cast<size_t>(n), L'\0');
   MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
   return w;
}

bool HttpsGet(const std::string& url, std::string& body, std::string& error, size_t maxBytes)
{
   const std::wstring wurl = Wide(url);
   URL_COMPONENTS uc {};
   uc.dwStructSize = sizeof(uc);
   wchar_t host[256] = {}, path[2048] = {};
   uc.lpszHostName = host;
   uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
   uc.lpszUrlPath = path;
   uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
   if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS)
   {
      error = "bad https URL";
      return false;
   }
   bool ok = false;
   HINTERNET session = WinHttpOpen(L"TeensyFX", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
   if (!session)
      session = WinHttpOpen(L"TeensyFX", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
   HINTERNET connect = nullptr, request = nullptr;
   do
   {
      if (!session)
      {
         error = "no network (WinHttpOpen failed)";
         break;
      }
      WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000);
      connect = WinHttpConnect(session, host, uc.nPort, 0);
      if (!connect)
      {
         error = "cannot connect";
         break;
      }
      request = WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
      if (!request || !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr))
      {
         error = "request failed (error " + std::to_string(GetLastError()) + ")";
         break;
      }
      DWORD status = 0, size = sizeof(status);
      WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
      if (status != 200)
      {
         error = "HTTP " + std::to_string(status);
         break;
      }
      body.clear();
      bool tooBig = false;
      for (;;)
      {
         DWORD avail = 0;
         if (!WinHttpQueryDataAvailable(request, &avail))
            break;
         if (avail == 0)
         {
            ok = true;
            break;
         }
         if (body.size() + avail > maxBytes)
         {
            tooBig = true;
            break;
         }
         const size_t at = body.size();
         body.resize(at + avail);
         DWORD read = 0;
         if (!WinHttpReadData(request, body.data() + at, avail, &read))
            break;
         body.resize(at + read);
      }
      if (tooBig)
         error = "too large (over " + std::to_string(maxBytes / 1024) + " KB)";
      else if (!ok)
         error = "download interrupted";
   } while (false);
   if (request) WinHttpCloseHandle(request);
   if (connect) WinHttpCloseHandle(connect);
   if (session) WinHttpCloseHandle(session);
   return ok;
}
#endif

// Pack ids become file names: keep them plain
bool ValidId(const std::string& id)
{
   if (id.empty() || id.size() > 64)
      return false;
   return std::all_of(id.begin(), id.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-'; });
}

// "file" of a manifest entry: relative to the manifest location (no "..", no absolute paths) or a https URL
bool ResolveFile(const std::string& manifest, const std::string& file, std::string& out)
{
   if (IsHttps(file))
   {
      out = file;
      return true;
   }
   if (file.empty() || file.find("..") != std::string::npos || file.find(':') != std::string::npos || file[0] == '/' || file[0] == '\\')
      return false;
   if (IsHttps(manifest))
   {
      const size_t slash = manifest.rfind('/');
      out = manifest.substr(0, slash + 1) + file;
      return true;
   }
   out = PathToUtf8(PathFromUtf8(manifest).parent_path() / PathFromUtf8(file));
   return true;
}

std::string JsonString(const std::string& s)
{
   std::string o = "\"";
   for (char c : s)
   {
      if (c == '"' || c == '\\')
         o += '\\', o += c;
      else if (static_cast<unsigned char>(c) < 0x20)
         o += ' ';
      else
         o += c;
   }
   return o + "\"";
}

int64_t Now() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

bool WriteFileAtomic(const std::filesystem::path& path, const std::string& data)
{
   auto tmp = path;
   tmp += ".tmp";
   {
      std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      if (!f)
         return false;
      f.write(data.data(), static_cast<std::streamsize>(data.size()));
      if (!f)
         return false;
   }
   std::error_code ec;
   std::filesystem::rename(tmp, path, ec);
   if (ec)
   {
      std::filesystem::remove(tmp, ec);
      return false;
   }
   return true;
}

void WriteIndex(const std::filesystem::path& dir, const std::vector<CachedPack>& packs, int64_t checked)
{
   std::string s = "{\n  \"checked\": " + std::to_string(checked) + ",\n  \"packs\": [";
   for (size_t i = 0; i < packs.size(); i++)
      s += std::string(i ? "," : "") + "\n    { \"id\": " + JsonString(packs[i].id) + ", \"version\": " + JsonString(packs[i].version) + ", \"file\": " + JsonString(packs[i].file) + " }";
   s += "\n  ]\n}\n";
   WriteFileAtomic(dir / kIndexFile, s);
}

} // namespace

bool FetchText(const std::string& urlOrPath, std::string& body, std::string& error, size_t maxBytes)
{
   if (IsHttps(urlOrPath))
   {
#ifdef _WIN32
      return HttpsGet(urlOrPath, body, error, maxBytes);
#else
      error = "downloads are only supported on Windows for now";
      return false;
#endif
   }
   if (urlOrPath.find("://") != std::string::npos)
   {
      error = "only https:// addresses are allowed";
      return false;
   }
   std::ifstream f(PathFromUtf8(urlOrPath), std::ios::binary);
   if (!f)
   {
      error = "cannot read " + urlOrPath;
      return false;
   }
   body.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
   if (body.size() > maxBytes)
   {
      error = "too large";
      return false;
   }
   return true;
}

std::vector<CachedPack> ListCachedPacks(const std::filesystem::path& cacheDir, int64_t* lastCheck)
{
   std::vector<CachedPack> out;
   if (lastCheck)
      *lastCheck = 0;
   JsonValue root;
   JsonError err;
   if (!ParseJsonFile(PathToUtf8(cacheDir / kIndexFile), root, err))
      return out;
   if (lastCheck)
      *lastCheck = static_cast<int64_t>(root["checked"].AsNumber(0));
   for (const JsonValue& p : root["packs"].Items())
   {
      CachedPack c { p["id"].AsString(""), p["version"].AsString(""), p["file"].AsString("") };
      if (ValidId(c.id) && !c.file.empty())
         out.push_back(c);
   }
   return out;
}

std::string PackUpdateResult::Summary() const
{
   if (skipped)
      return "checked recently, next check later";
   if (!ok)
      return "update failed: " + error;
   std::string s;
   auto add = [&](int n, const char* what) {
      if (n > 0)
         s += (s.empty() ? "" : ", ") + std::to_string(n) + " " + what;
   };
   add(downloaded, "new");
   add(updated, "updated");
   add(unchanged, "up to date");
   add(removed, "removed");
   add(failed, "failed");
   return s.empty() ? "no packs listed" : s;
}

PackUpdateResult UpdatePacks(const PackUpdateOptions& o)
{
   PackUpdateResult r;
   std::error_code ec;
   std::filesystem::create_directories(o.cacheDir, ec);
   int64_t lastCheck = 0;
   std::vector<CachedPack> cached = ListCachedPacks(o.cacheDir, &lastCheck);
   const int64_t now = Now();
   if (!o.force && lastCheck > 0 && now - lastCheck < static_cast<int64_t>(o.minHours) * 3600 && now >= lastCheck)
   {
      r.ok = true;
      r.skipped = true;
      return r;
   }

   std::string text;
   if (!FetchText(o.manifestUrl, text, r.error, kMaxManifest))
   {
      r.error = "pack index: " + r.error;
      return r;
   }
   JsonValue manifest;
   JsonError jerr;
   if (!ParseJson(text, manifest, jerr) || manifest["format"].AsString("") != "ledfx-manifest")
   {
      r.error = "pack index is not a TeensyFX manifest" + (jerr.message.empty() ? std::string() : " (" + jerr.ToString() + ")");
      return r;
   }

   std::map<std::string, CachedPack> byId;
   for (const CachedPack& c : cached)
      byId[c.id] = c;
   std::vector<CachedPack> kept;
   std::set<std::string> listed;
   bool cancelled = false;
   for (const JsonValue& entry : manifest["packs"].Items())
   {
      if (!cancelled && o.cancel && o.cancel->load())
      {
         cancelled = true;
         r.messages.push_back("stopped early (closing), the remaining packs are checked at the next start");
      }
      if (cancelled)
      {
         // keep what is cached, download nothing more
         const auto prev = byId.find(entry["id"].AsString(""));
         if (prev != byId.end() && !listed.count(prev->first))
         {
            listed.insert(prev->first);
            kept.push_back(prev->second);
         }
         continue;
      }
      const std::string id = entry["id"].AsString("");
      const std::string version = entry["version"].AsString("");
      const std::string file = entry["file"].AsString("");
      if (!ValidId(id) || listed.count(id))
      {
         r.messages.push_back("skipped an entry with a bad or repeated id '" + id + "'");
         continue;
      }
      listed.insert(id);
      const std::string localName = id + ".ledfx.json";
      const auto it = byId.find(id);
      if (it != byId.end() && it->second.version == version && std::filesystem::exists(o.cacheDir / localName, ec))
      {
         r.unchanged++;
         kept.push_back(it->second);
         continue;
      }
      std::string source;
      if (!ResolveFile(o.manifestUrl, file, source))
      {
         r.failed++;
         r.messages.push_back(id + ": bad file '" + file + "'");
         if (it != byId.end())
            kept.push_back(it->second);
         continue;
      }
      std::string body, error;
      LedFxPack pack;
      ParseReport report;
      JsonValue root;
      if (!FetchText(source, body, error, kMaxPack))
         error = "download: " + error;
      else if (!ParseJson(body, root, jerr))
         error = "not JSON (" + jerr.ToString() + ")";
      else if (!ParseLedFx(root, pack, report))
         error = "not a valid pack: " + report.error;
      else if (!WriteFileAtomic(o.cacheDir / localName, body))
         error = "cannot write " + PathToUtf8(o.cacheDir / localName);
      if (!error.empty())
      {
         r.failed++;
         r.messages.push_back(id + ": " + error);
         if (it != byId.end())
            kept.push_back(it->second); // keep the previous version
         continue;
      }
      (it == byId.end() ? r.downloaded : r.updated)++;
      r.messages.push_back(id + ": " + (it == byId.end() ? "downloaded" : "updated to") + " version " + version + " (" + pack.name + ")");
      kept.push_back({ id, version, localName });
   }
   if (cancelled)
   {
      WriteIndex(o.cacheDir, kept, lastCheck); // not a full check: try again at the next start
      r.ok = true;
      return r;
   }
   // packs no longer listed
   for (const CachedPack& c : cached)
      if (!listed.count(c.id))
      {
         std::filesystem::remove(o.cacheDir / (c.id + ".ledfx.json"), ec);
         r.removed++;
         r.messages.push_back(c.id + ": removed (no longer listed)");
      }
   // a failed pack is tried again at the next start, not a day later
   WriteIndex(o.cacheDir, kept, r.failed > 0 ? lastCheck : now);
   r.ok = true;
   return r;
}

} // namespace teensyfx
