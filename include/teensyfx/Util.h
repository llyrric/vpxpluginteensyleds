// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - small string / path helpers
#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace teensyfx {

// UTF-8 std::string <-> filesystem path (portable, avoids the deprecated u8path)
inline std::filesystem::path PathFromUtf8(const std::string& s)
{
   return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

inline std::string PathToUtf8(const std::filesystem::path& p)
{
   const std::u8string u = p.u8string();
   return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

inline std::string ToLower(std::string_view s)
{
   std::string out(s);
   std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
   return out;
}

inline std::string ToUpper(std::string_view s)
{
   std::string r(s);
   for (char& c : r)
      c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
   return r;
}

inline std::string Trim(std::string_view s)
{
   size_t a = 0, b = s.size();
   while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
   while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
   return std::string(s.substr(a, b - a));
}

inline std::vector<std::string> Split(std::string_view s, char sep)
{
   std::vector<std::string> out;
   size_t start = 0;
   for (size_t i = 0; i <= s.size(); i++)
      if (i == s.size() || s[i] == sep)
      {
         out.emplace_back(s.substr(start, i - start));
         start = i + 1;
      }
   return out;
}

inline bool IEquals(std::string_view a, std::string_view b)
{
   if (a.size() != b.size())
      return false;
   for (size_t i = 0; i < a.size(); i++)
      if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
         return false;
   return true;
}

} // namespace teensyfx
