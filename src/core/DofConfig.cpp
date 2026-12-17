// SPDX-License-Identifier: GPL-3.0-or-later
// DOF table config parsing. The rules (and their quirks) follow DirectOutput / libdof:
// LedControlConfig.ParseLedControlIni, TableConfigColumnList, TableConfigSetting.ParseSettingData.
#include "teensyfx/DofConfig.h"
#include "teensyfx/Log.h"
#include "teensyfx/Util.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <sstream>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_GIF
#define STBI_NO_STDIO
#define STBI_FAILURE_USERMSG
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include "stb_image.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace teensyfx::dof {

namespace {

std::string Upper(std::string_view s)
{
   std::string r(s);
   for (char& c : r)
      c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
   return r;
}

bool StartsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
bool EndsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }

// DOF StringExtensions.IsInteger: optional sign, digits
bool IsInteger(std::string_view s)
{
   size_t i = 0;
   if (!s.empty() && (s[0] == '-' || s[0] == '+'))
      i = 1;
   if (i >= s.size())
      return false;
   for (; i < s.size(); i++)
      if (!std::isdigit(static_cast<unsigned char>(s[i])))
         return false;
   return true;
}

int ToInt(std::string_view s)
{
   long long v = 0;
   bool neg = false;
   size_t i = 0;
   if (!s.empty() && (s[0] == '-' || s[0] == '+'))
   {
      neg = s[0] == '-';
      i = 1;
   }
   for (; i < s.size(); i++)
   {
      v = v * 10 + (s[i] - '0');
      if (v > INT_MAX)
         v = INT_MAX;
   }
   return static_cast<int>(neg ? -v : v);
}

bool IsHex(std::string_view s)
{
   if (s.empty())
      return false;
   for (char c : s)
      if (!std::isxdigit(static_cast<unsigned char>(c)))
         return false;
   return true;
}

int HexToInt(std::string_view s) { return static_cast<int>(std::strtol(std::string(s).c_str(), nullptr, 16)); }

int Limit(int v, int lo, int hi) { return std::clamp(v, lo, hi); }

std::vector<std::string> SplitNonEmpty(std::string_view s, char sep)
{
   std::vector<std::string> out;
   size_t start = 0;
   for (size_t i = 0; i <= s.size(); i++)
   {
      if (i == s.size() || s[i] == sep)
      {
         if (i > start)
            out.emplace_back(s.substr(start, i - start));
         start = i + 1;
      }
   }
   return out;
}

// Splits at sep outside of brackets (TableConfigColumnList.SplitColumns / TableConfigColumn.SplitSettings)
std::vector<std::string> SplitOutsideBrackets(std::string_view s, char sep)
{
   std::vector<std::string> l;
   int brackets = 0;
   size_t lp = 0;
   for (size_t p = 0; p < s.size(); p++)
   {
      if (s[p] == '(')
         brackets++;
      else if (s[p] == ')')
         brackets--;
      if (s[p] == sep && brackets <= 0)
      {
         l.emplace_back(s.substr(lp, p - lp));
         lp = p + 1;
         brackets = 0;
      }
   }
   if (lp < s.size())
      l.emplace_back(s.substr(lp));
   return l;
}

void ReplaceAll(std::string& s, const std::string& from, const std::string& to)
{
   if (from.empty())
      return;
   size_t pos = 0;
   while ((pos = s.find(from, pos)) != std::string::npos)
   {
      s.replace(pos, from.size(), to);
      pos += to.size();
   }
}

bool ParseHexColor(std::string_view text, Rgba8& c)
{
   // "#RRGGBB" or "#RRGGBBAA"
   if (text.size() != 7 && text.size() != 9)
      return false;
   if (text[0] != '#' || !IsHex(text.substr(1)))
      return false;
   c.r = static_cast<uint8_t>(HexToInt(text.substr(1, 2)));
   c.g = static_cast<uint8_t>(HexToInt(text.substr(3, 2)));
   c.b = static_cast<uint8_t>(HexToInt(text.substr(5, 2)));
   c.a = text.size() == 9 ? static_cast<uint8_t>(HexToInt(text.substr(7, 2))) : 255;
   return true;
}

bool IsValidElement(const std::string& e)
{
   if (e.size() < 2)
      return false;
   if (e[0] == '$')
   {
      for (size_t j = 1; j < e.size(); j++)
         if (!std::isalnum(static_cast<unsigned char>(e[j])) && e[j] != '_')
            return false;
      return true;
   }
   switch (e[0])
   {
   case 'L': case 'W': case 'S': case 'G': case 'M': case 'N': case 'E': case 'D': case 'C': case 'B':
      return IsInteger(e.substr(1));
   default:
      return false;
   }
}

bool AllLetters(std::string_view s)
{
   for (char c : s)
      if (!std::isalpha(static_cast<unsigned char>(c)) && c != '_')
         return false;
   return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Settings

bool ParseSetting(const std::string& settingData, Setting& st, std::string& error)
{
   std::string s = Trim(Upper(settingData));
   if (StartsWith(s, "("))
   {
      int brackets = 1;
      int closing = -1;
      for (size_t i = 1; i < s.size(); i++)
      {
         if (s[i] == '(')
            brackets++;
         else if (s[i] == ')')
            brackets--;
         if (brackets == 0)
         {
            closing = static_cast<int>(i);
            break;
         }
      }
      if (closing <= 0)
      {
         error = "no closing bracket in condition '" + settingData + "'";
         return false;
      }
      st.condition = s.substr(0, static_cast<size_t>(closing) + 1);
      st.control = Setting::Control::Condition;
      s = Trim(s.substr(st.condition.size()));
   }
   else
   {
      if (s.empty())
      {
         error = "empty setting";
         return false;
      }
      int triggerEnd = -1;
      char lastChar = 0;
      for (size_t i = 0; i + 1 < s.size(); i++)
      {
         if (s[i] == ' ' && lastChar != '|' && lastChar != 0)
         {
            triggerEnd = static_cast<int>(i);
            break;
         }
         if (s[i] != ' ')
            lastChar = s[i];
      }
      if (triggerEnd == -1)
         triggerEnd = static_cast<int>(s.size());
      const std::string trigger = Trim(s.substr(0, static_cast<size_t>(triggerEnd)));
      if (trigger == "ON" || trigger == "1")
         st.control = Setting::Control::FixedOn;
      else if (trigger == "OFF" || trigger == "0")
         st.control = Setting::Control::FixedOff;
      else if (trigger == "B" || trigger == "BLINK")
      {
         st.control = Setting::Control::FixedOn;
         st.blink = -1;
         st.blinkIntervalMs = 1000;
      }
      else
      {
         for (const std::string& element : Split(trigger, '|'))
         {
            if (!IsValidElement(Trim(element)))
            {
               error = "can't parse trigger '" + trigger + "'";
               return false;
            }
         }
         st.control = Setting::Control::Controlled;
         st.trigger = trigger;
      }
      // DOF removes trigger.length() characters from the (untrimmed) remainder
      s = Trim(s.substr(std::min(s.size(), trigger.size())));
   }

   int integerCount = 0;
   for (const std::string& part : SplitNonEmpty(s, ' '))
   {
      const std::string& p = part; // already upper case
      auto num = [&](size_t prefix) { return IsInteger(std::string_view(p).substr(prefix)); };
      auto val = [&](size_t prefix) { return ToInt(std::string_view(p).substr(prefix)); };
      if (p == "BLINK")
      {
         st.blink = -1;
         st.blinkIntervalMs = 1000;
      }
      else if (p == "INVERT")
         st.invert = true;
      else if (p == "NOBOOL")
         st.noBool = true;
      else if (p.size() > 3 && StartsWith(p, "APS") && num(3)) { st.plasmaSpeed = val(3); st.isPlasma = st.isArea = true; }
      else if (p.size() > 3 && StartsWith(p, "APD") && num(3)) { st.plasmaDensity = val(3); st.isPlasma = st.isArea = true; }
      else if (p.size() > 3 && StartsWith(p, "APC")) { st.colorName2 = p.substr(3); st.isPlasma = st.isArea = true; }
      else if (p.size() > 3 && StartsWith(p, "SHP")) { st.shapeName = Trim(p.substr(3)); st.isArea = true; }
      else if (p.size() > 3 && StartsWith(p, "ABT") && num(3)) { st.bitmapTop = val(3); st.isArea = st.isBitmap = true; }
      else if (p.size() > 3 && StartsWith(p, "ABL") && num(3)) { st.bitmapLeft = val(3); st.isArea = st.isBitmap = true; }
      else if (p.size() > 3 && StartsWith(p, "ABW") && num(3)) { st.bitmapWidth = val(3); st.isArea = st.isBitmap = true; }
      else if (p.size() > 3 && StartsWith(p, "ABH") && num(3)) { st.bitmapHeight = val(3); st.isArea = st.isBitmap = true; }
      else if (p.size() > 3 && StartsWith(p, "ABF") && num(3)) { st.bitmapFrame = val(3); st.isArea = st.isBitmap = true; }
      else if (p.size() > 3 && StartsWith(p, "AAS") && num(3)) { st.animStepSize = val(3); st.isArea = st.isBitmap = true; }
      else if (p.size() > 3 && StartsWith(p, "AAC") && num(3)) { st.animStepCount = val(3); st.isArea = st.isBitmap = true; }
      else if (p.size() > 3 && StartsWith(p, "AAF") && num(3)) { st.animFrameMs = 1000 / std::max(10, val(3)); st.isArea = st.isBitmap = true; }
      else if (p.size() == 4 && StartsWith(p, "AAD")) { st.animDirection = p[3]; st.isArea = st.isBitmap = true; }
      else if (p.size() == 4 && StartsWith(p, "AAB")) { st.animBehaviour = p[3]; st.isArea = st.isBitmap = true; }
      else if (p.size() > 5 && StartsWith(p, "AFDEN") && num(5)) { st.flickerDensity = val(5); st.isArea = true; }
      else if (p.size() > 5 && StartsWith(p, "AFMIN") && num(5)) { st.flickerMinMs = val(5); st.isArea = true; }
      else if (p.size() > 5 && StartsWith(p, "AFMAX") && num(5)) { st.flickerMaxMs = val(5); st.isArea = true; }
      else if (p.size() > 6 && StartsWith(p, "AFFADE") && num(6)) { st.flickerFadeMs = val(6); st.isArea = true; }
      else if (p.size() > 2 && StartsWith(p, "AT") && num(2)) { st.areaTop = Limit(val(2), 0, 100); st.isArea = true; }
      else if (p.size() > 2 && StartsWith(p, "AL") && num(2)) { st.areaLeft = Limit(val(2), 0, 100); st.isArea = true; }
      else if (p.size() > 2 && StartsWith(p, "AW") && num(2)) { st.areaWidth = Limit(val(2), 0, 100); st.isArea = true; }
      else if (p.size() > 2 && StartsWith(p, "AH") && num(2)) { st.areaHeight = Limit(val(2), 0, 100); st.isArea = true; }
      else if (p.size() > 2 && StartsWith(p, "AA") && num(2)) { st.areaAcceleration = val(2); st.isArea = true; }
      else if (p.size() > 3 && StartsWith(p, "ASA") && num(3)) { st.areaAcceleration = val(3); st.isArea = true; }
      else if (p.size() > 2 && StartsWith(p, "AS") && num(2)) { st.areaSpeed = Limit(val(2), 1, 10000); st.isArea = true; }
      else if (p.size() > 3 && StartsWith(p, "ASS") && num(3)) { st.areaSpeed = Limit(val(3), 1, 10000); st.isArea = true; }
      else if (p.size() > 5 && StartsWith(p, "ASS") && EndsWith(p, "MS") && IsInteger(std::string_view(p).substr(3, p.size() - 5)))
      {
         const int ms = ToInt(std::string_view(p).substr(3, p.size() - 5));
         st.areaSpeed = Limit(ms > 0 ? static_cast<int>(100000.0 / ms) : 100000, 10, 100000);
         st.isArea = true;
      }
      else if (p.size() == 3 && StartsWith(p, "AD")) { st.areaDirection = p[2]; st.hasAreaDirection = st.isArea = true; }
      else if (p.size() == 4 && StartsWith(p, "ASD")) { st.areaDirection = p[3]; st.hasAreaDirection = st.isArea = true; }
      else if (p.size() > 3 && StartsWith(p, "MAX") && num(3)) st.maxDurationMs = std::max(0, val(3));
      else if (p.size() > 3 && StartsWith(p, "BNP") && num(3)) st.blinkIntervalMsNested = std::max(0, val(3));
      else if (p.size() > 4 && StartsWith(p, "BNPW") && num(4)) st.blinkPulseWidthNested = Limit(val(4), 1, 99);
      else if (p.size() > 3 && StartsWith(p, "BPW") && num(3)) st.blinkPulseWidth = Limit(val(3), 1, 99);
      else if (p.size() > 3 && StartsWith(p, "BL#") && IsHex(std::string_view(p).substr(3))) st.blinkLow = Limit(HexToInt(std::string_view(p).substr(3)), 0, 255);
      else if (p.size() > 2 && StartsWith(p, "BL") && num(2)) st.blinkLow = static_cast<int>(Limit(val(2), 0, 48) * 5.3125);
      else if (p.size() > 1 && p[0] == 'E' && num(1)) st.extDurationMs = std::max(0, val(1));
      else if (p.size() > 2 && StartsWith(p, "I#") && IsHex(std::string_view(p).substr(2))) st.intensity = Limit(HexToInt(std::string_view(p).substr(2)), 0, 255);
      else if (p.size() > 1 && p[0] == 'I' && num(1)) st.intensity = static_cast<int>(Limit(val(1), 0, 48) * 5.3125);
      else if (p.size() > 1 && p[0] == 'L' && num(1)) st.layer = val(1);
      else if (p.size() > 1 && p[0] == 'W' && num(1)) st.waitMs = std::max(0, val(1));
      else if (p.size() > 1 && p[0] == 'M' && num(1)) st.minDurationMs = std::max(0, val(1));
      else if (p.size() > 1 && p[0] == 'F' && num(1)) st.fadeUpMs = st.fadeDownMs = std::max(0, val(1));
      else if (p.size() > 2 && StartsWith(p, "FU") && num(2)) st.fadeUpMs = std::max(0, val(2));
      else if (p.size() > 2 && StartsWith(p, "FD") && num(2)) st.fadeDownMs = std::max(0, val(2));
      else if (IsInteger(p))
      {
         if (integerCount == 0)
         {
            if (st.blink == -1)
            {
               st.blinkIntervalMs = std::max(1, ToInt(p));
               st.durationMs = 0;
            }
            else
               st.durationMs = std::max(1, ToInt(p));
         }
         else if (integerCount == 1)
         {
            if (st.blink != -1)
            {
               st.blink = std::max(1, ToInt(p));
               if (st.durationMs > 0 && st.blink >= 1)
               {
                  st.blinkIntervalMs = std::max(1, st.durationMs / st.blink);
                  st.durationMs = 0;
               }
            }
         }
         else
         {
            error = "more than 2 numbers without a type in '" + settingData + "'";
            return false;
         }
         integerCount++;
      }
      else if (p[0] == '#' && (p.size() == 7 || p.size() == 9) && IsHex(std::string_view(p).substr(1)))
         st.colorName = p;
      else if (p.size() > 2 && AllLetters(p))
         st.colorName = p;
      else
      {
         error = "can't parse '" + p + "' in '" + settingData + "'";
         return false;
      }
   }
   return true;
}

bool Column::IsArea() const
{
   for (const Setting& s : settings)
      if (s.isArea)
         return true;
   return false;
}

int Column::RequiredOutputs() const
{
   for (const Setting& s : settings)
      if (s.HasColor())
         return 3;
   return 1;
}

// ---------------------------------------------------------------------------
// Ini file

bool IniFile::Load(const std::filesystem::path& path, std::string& error)
{
   std::ifstream f(path, std::ios::binary);
   if (!f)
   {
      error = "can't read " + PathToUtf8(path);
      return false;
   }
   std::stringstream ss;
   ss << f.rdbuf();
   const std::string data = ss.str();

   m_version.clear();
   m_variables.clear();
   m_tableVariables.clear();
   m_colors.clear();
   m_lines.clear();

   std::string section;
   std::vector<std::string> tableVariableLines;
   size_t start = 0;
   while (start < data.size())
   {
      size_t end = data.find_first_of("\r\n", start);
      if (end == std::string::npos)
         end = data.size();
      std::string line = Trim(std::string_view(data).substr(start, end - start));
      start = end + 1;
      if (line.empty() || line[0] == '#')
         continue;
      if (line.front() == '[' && line.back() == ']' && line.size() > 2)
      {
         section = line;
         continue;
      }
      if (section == "[version]")
      {
         if (StartsWith(ToLower(line), "version="))
            m_version = line.substr(8);
      }
      else if (section == "[Colors DOF]" || section == "[Colors LedWiz]")
      {
         // name=r,g,b[,a] (0..48 scale) or name=#RRGGBB[AA]
         const auto nv = Split(line, '=');
         if (nv.size() != 2)
            continue;
         Rgba8 c;
         const auto values = Split(nv[1], ',');
         if ((values.size() == 3 || values.size() == 4) && std::all_of(values.begin(), values.end(), [](const std::string& v) { return IsInteger(v); }))
         {
            c.r = static_cast<uint8_t>(Limit(ToInt(values[0]), 0, 48) * 5.3125);
            c.g = static_cast<uint8_t>(Limit(ToInt(values[1]), 0, 48) * 5.3125);
            c.b = static_cast<uint8_t>(Limit(ToInt(values[2]), 0, 48) * 5.3125);
            c.a = values.size() == 4 ? static_cast<uint8_t>(Limit(ToInt(values[3]), 0, 48) * 5.3125) : (c.r + c.g + c.b == 0 ? 0 : 255);
         }
         else if (!ParseHexColor(nv[1], c))
            continue;
         m_colors.emplace(ToLower(nv[0]), c); // first definition wins
      }
      else if (section == "[Variables DOF]")
      {
         const size_t p = line.find('=');
         if (p != std::string::npos && p > 0)
         {
            std::string key = Trim(line.substr(0, p));
            std::string value = Trim(line.substr(p + 1));
            auto it = std::find_if(m_variables.begin(), m_variables.end(), [&](const auto& kv) { return kv.first == key; });
            if (it != m_variables.end())
               it->second = value;
            else
               m_variables.emplace_back(std::move(key), std::move(value));
         }
      }
      else if (section == "[TableVariables]")
         tableVariableLines.push_back(line);
      else if (section == "[Config DOF]" || section == "[Config outs]")
      {
         const size_t comma = line.find(',');
         const std::string rom = Upper(Trim(line.substr(0, comma)));
         if (rom.empty())
            continue;
         if (std::any_of(m_lines.begin(), m_lines.end(), [&](const auto& l) { return l.first == rom; }))
            continue; // DOF keeps the first line of a rom
         m_lines.emplace_back(rom, line);
      }
   }

   // [TableVariables]: "rom,name=value/name2={value with /}/..."
   for (const std::string& d : tableVariableLines)
   {
      const size_t tp = d.find(',');
      if (tp == std::string::npos || tp == 0)
         continue;
      const std::string table = Upper(Trim(d.substr(0, tp)));
      auto& vars = m_tableVariables[table];
      const std::string vd = Trim(d.substr(tp + 1));
      size_t pos = 0, lastPos = 0;
      while (pos < vd.size())
      {
         pos = vd.find('=', lastPos);
         if (pos == std::string::npos || pos - lastPos < 1)
            break;
         const std::string name = Trim(vd.substr(lastPos, pos - lastPos));
         std::string value;
         pos++;
         if (pos < vd.size())
         {
            lastPos = pos;
            if (vd[pos] == '{')
            {
               pos = vd.find('}', lastPos);
               if (pos == std::string::npos)
                  break;
               value = vd.substr(lastPos + 1, pos - lastPos - 1);
               pos++;
               while (pos < vd.size() && vd[pos] == ' ')
                  pos++;
               if (pos < vd.size() && vd[pos] != '/')
                  break;
            }
            else
            {
               pos = vd.find('/', lastPos);
               if (pos == std::string::npos)
                  pos = vd.size();
               value = Trim(vd.substr(lastPos, pos - lastPos));
            }
         }
         if (std::none_of(vars.begin(), vars.end(), [&](const auto& kv) { return kv.first == name; }))
            vars.emplace_back(name, value);
         lastPos = pos + 1;
      }
   }

   if (m_colors.empty())
   {
      error = "no [Colors DOF] section in " + PathToUtf8(path);
      return false;
   }
   if (m_lines.empty())
   {
      error = "no table configs in " + PathToUtf8(path);
      return false;
   }
   return true;
}

const std::string* IniFile::FindLine(const std::string& rom, int& matchLevel) const
{
   matchLevel = 0;
   if (rom.empty())
      return nullptr;
   const std::string r = Upper(rom);
   for (const auto& l : m_lines)
      if (l.first == r)
      {
         matchLevel = 1;
         return &l.second;
      }
   for (const auto& l : m_lines)
      if (StartsWith(r, l.first + "_"))
      {
         matchLevel = 2;
         return &l.second;
      }
   // DOF compares this last case sensitively, against the name as written
   for (const auto& l : m_lines)
   {
      const std::string written = Trim(l.second.substr(0, l.second.find(',')));
      if (StartsWith(rom, written))
      {
         matchLevel = 3;
         return &l.second;
      }
   }
   return nullptr;
}

std::vector<std::string> IniFile::RomNames() const
{
   std::vector<std::string> r;
   r.reserve(m_lines.size());
   for (const auto& l : m_lines)
      r.push_back(Trim(l.second.substr(0, l.second.find(','))));
   return r;
}

bool IniFile::FindColor(const std::string& name, Rgba8& out) const
{
   auto it = m_colors.find(ToLower(name));
   if (it == m_colors.end())
      return false;
   out = it->second;
   return true;
}

bool IniFile::ParseTable(const std::string& rawLine, TableConfig& out) const
{
   std::string line = Trim(rawLine);
   const size_t tp = line.find(',');
   if (tp == std::string::npos || tp == 0)
      return false;
   // Table variables of this rom, then global variables
   auto tv = m_tableVariables.find(Upper(Trim(line.substr(0, tp))));
   if (tv != m_tableVariables.end())
      for (const auto& [name, value] : tv->second)
      {
         std::string n = name;
         if (!StartsWith(n, "@")) n = "@" + n;
         if (!EndsWith(n, "@")) n += "@";
         ReplaceAll(line, n, value);
      }
   for (const auto& [name, value] : m_variables)
   {
      std::string n = name;
      if (!StartsWith(n, "@")) n = "@" + n;
      if (!EndsWith(n, "@")) n += "@";
      ReplaceAll(line, n, value);
   }

   const auto cols = SplitOutsideBrackets(line, ',');
   if (cols.size() < 2)
      return false;
   out = {};
   out.romName = Trim(cols[0]);
   int lastWithData = -1;
   for (int i = 1; i < static_cast<int>(cols.size()); i++)
      if (!Trim(cols[static_cast<size_t>(i)]).empty())
         lastWithData = i;
   int firstOutput = 1;
   for (int i = 1; i <= lastWithData; i++)
   {
      Column c;
      c.number = i;
      c.firstOutput = firstOutput;
      for (const std::string& part : SplitOutsideBrackets(cols[static_cast<size_t>(i)], '/'))
      {
         if (Trim(part).empty())
            continue;
         Setting st;
         std::string err;
         if (!ParseSetting(part, st, err))
         {
            c.errors.push_back(err);
            continue;
         }
         if (st.control != Setting::Control::FixedOff)
            c.settings.push_back(std::move(st));
      }
      firstOutput += c.RequiredOutputs();
      out.columns.push_back(std::move(c));
   }
   return true;
}

// ---------------------------------------------------------------------------
// Images and shapes

static std::string ReadFile(const std::filesystem::path& path)
{
   std::ifstream f(path, std::ios::binary);
   if (!f)
      return {};
   std::stringstream ss;
   ss << f.rdbuf();
   return ss.str();
}

bool Image::Load(const std::filesystem::path& path, std::string& error)
{
   const std::string data = ReadFile(path);
   if (data.empty())
   {
      error = "can't read " + PathToUtf8(path);
      return false;
   }
   frames.clear();
   const auto* bytes = reinterpret_cast<const stbi_uc*>(data.data());
   const int len = static_cast<int>(data.size());
   int w = 0, h = 0, n = 0, z = 0;
   if (ToLower(PathToUtf8(path.extension())) == ".gif")
   {
      int* delays = nullptr;
      stbi_uc* px = stbi_load_gif_from_memory(bytes, len, &delays, &w, &h, &z, &n, 4);
      if (!px)
      {
         error = std::string("can't decode ") + PathToUtf8(path) + ": " + stbi_failure_reason();
         return false;
      }
      for (int f = 0; f < z; f++)
      {
         std::vector<Rgba8> frame(static_cast<size_t>(w) * static_cast<size_t>(h));
         std::memcpy(frame.data(), px + static_cast<size_t>(f) * frame.size() * 4, frame.size() * 4);
         frames.push_back(std::move(frame));
      }
      stbi_image_free(px);
      stbi_image_free(delays);
   }
   else
   {
      stbi_uc* px = stbi_load_from_memory(bytes, len, &w, &h, &n, 4);
      if (!px)
      {
         error = std::string("can't decode ") + PathToUtf8(path) + ": " + stbi_failure_reason();
         return false;
      }
      std::vector<Rgba8> frame(static_cast<size_t>(w) * static_cast<size_t>(h));
      std::memcpy(frame.data(), px, frame.size() * 4);
      frames.push_back(std::move(frame));
      stbi_image_free(px);
   }
   width = w;
   height = h;
   return !frames.empty();
}

Rgba8 Image::Pixel(int frame, int x, int y) const
{
   if (frame < 0 || frame >= static_cast<int>(frames.size()) || x < 0 || y < 0 || x >= width || y >= height)
      return {};
   return frames[static_cast<size_t>(frame)][static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
}

std::vector<std::vector<Rgba8>> Image::Clip(int frame, int rw, int rh, int left, int top, int sw, int sh) const
{
   left = std::clamp(left, 0, std::max(0, width - 1));
   top = std::clamp(top, 0, std::max(0, height - 1));
   if (sw < 0) sw = width - left;
   if (sh < 0) sh = height - top;
   rw = std::max(0, rw);
   rh = std::max(0, rh);
   std::vector<std::vector<Rgba8>> result(static_cast<size_t>(rw), std::vector<Rgba8>(static_cast<size_t>(rh)));
   if (rw == 0 || rh == 0 || sw <= 0 || sh <= 0)
      return result;
   // Box filter: each result pixel averages the source rectangle it covers (fractional edges weighted)
   const double pw = static_cast<double>(sw) / rw, ph = static_cast<double>(sh) / rh;
   for (int y = 0; y < rh; y++)
   {
      const double y0 = top + y * ph, y1 = y0 + ph;
      for (int x = 0; x < rw; x++)
      {
         const double x0 = left + x * pw, x1 = x0 + pw;
         double r = 0, g = 0, b = 0, a = 0;
         for (int ys = static_cast<int>(std::floor(y0)); ys < static_cast<int>(std::ceil(y1)); ys++)
         {
            const double wy = std::min(y1, ys + 1.0) - std::max(y0, static_cast<double>(ys));
            if (wy <= 0) continue;
            for (int xs = static_cast<int>(std::floor(x0)); xs < static_cast<int>(std::ceil(x1)); xs++)
            {
               const double wx = std::min(x1, xs + 1.0) - std::max(x0, static_cast<double>(xs));
               if (wx <= 0) continue;
               const Rgba8 p = Pixel(frame, xs, ys);
               const double w = wx * wy;
               r += p.r * w; g += p.g * w; b += p.b * w; a += p.a * w;
            }
         }
         const double n = pw * ph;
         auto c8 = [n](double v) { return static_cast<uint8_t>(std::clamp(v / n, 0.0, 255.0)); };
         result[static_cast<size_t>(x)][static_cast<size_t>(y)] = { c8(r), c8(g), c8(b), c8(a) };
      }
   }
   return result;
}

// Minimal reader for the flat XML files DOF uses: returns the text of <tag> inside a block
static std::string XmlValue(const std::string& block, const std::string& tag)
{
   const std::string open = "<" + tag + ">", close = "</" + tag + ">";
   const size_t a = block.find(open);
   if (a == std::string::npos)
      return {};
   const size_t b = block.find(close, a + open.size());
   if (b == std::string::npos)
      return {};
   return Trim(block.substr(a + open.size(), b - a - open.size()));
}

static void XmlBlocks(const std::string& xml, const std::string& tag, const std::function<void(const std::string&)>& fn)
{
   const std::string open = "<" + tag + ">", close = "</" + tag + ">";
   size_t pos = 0;
   while ((pos = xml.find(open, pos)) != std::string::npos)
   {
      const size_t end = xml.find(close, pos);
      if (end == std::string::npos)
         break;
      fn(xml.substr(pos + open.size(), end - pos - open.size()));
      pos = end + close.size();
   }
}

static int XmlInt(const std::string& block, const std::string& tag, int def)
{
   const std::string v = XmlValue(block, tag);
   return IsInteger(v) ? ToInt(v) : def;
}

bool ShapeLibrary::Load(const std::filesystem::path& xmlPath, std::string& error)
{
   const std::string xml = ReadFile(xmlPath);
   if (xml.empty())
   {
      error = "can't read " + PathToUtf8(xmlPath);
      return false;
   }
   m_shapes.clear();
   auto readShape = [&](const std::string& b, bool animated) {
      Shape s;
      s.name = XmlValue(b, "Name");
      if (s.name.empty())
         return;
      s.frame = XmlInt(b, "BitmapFrameNumber", 0);
      s.left = XmlInt(b, "BitmapLeft", 0);
      s.top = XmlInt(b, "BitmapTop", 0);
      s.width = XmlInt(b, "BitmapWidth", -1);
      s.height = XmlInt(b, "BitmapHeight", -1);
      s.animated = animated;
      if (animated)
      {
         s.animFrameCount = XmlInt(b, "AnimationFrameCount", 1);
         s.animStepSize = XmlInt(b, "AnimationStepSize", 1);
         s.animFrameMs = XmlInt(b, "AnimationFrameDurationMs", 30);
         const std::string dir = XmlValue(b, "AnimationStepDirection");
         s.animDirection = dir == "Right" ? 'R' : dir == "Down" ? 'D' : 'F';
         const std::string beh = XmlValue(b, "AnimationBehaviour");
         s.animBehaviour = beh == "Once" ? 'O' : beh == "Continue" ? 'C' : 'L';
      }
      m_shapes.emplace(ToLower(s.name), s);
   };
   XmlBlocks(xml, "Shape", [&](const std::string& b) { readShape(b, false); });
   XmlBlocks(xml, "ShapeAnimated", [&](const std::string& b) { readShape(b, true); });

   // {DllDir}\DirectOutputShapes.png: we look next to the xml
   std::string pattern = XmlValue(xml, "BitmapFilePattern");
   std::string file = pattern.substr(pattern.find_last_of("\\/") == std::string::npos ? 0 : pattern.find_last_of("\\/") + 1);
   if (file.empty())
      file = "DirectOutputShapes.png";
   std::string imgError;
   if (!m_image.Load(xmlPath.parent_path() / PathFromUtf8(file), imgError))
   {
      error = imgError;
      return false;
   }
   return !m_shapes.empty();
}

const Shape* ShapeLibrary::Find(const std::string& name) const
{
   auto it = m_shapes.find(ToLower(name));
   return it == m_shapes.end() ? nullptr : &it->second;
}

bool TableMappings::Load(const std::filesystem::path& xmlPath, std::string& error)
{
   const std::string xml = ReadFile(xmlPath);
   if (xml.empty())
   {
      error = "can't read " + PathToUtf8(xmlPath);
      return false;
   }
   m_map.clear();
   XmlBlocks(xml, "Mapping", [&](const std::string& b) {
      const std::string t = XmlValue(b, "TableName"), r = XmlValue(b, "RomName");
      if (!t.empty() && !r.empty())
         m_map.emplace_back(ToLower(t), r);
   });
   return true;
}

std::string TableMappings::Find(const std::string& tableName) const
{
   const std::string t = ToLower(Trim(tableName));
   if (t.empty())
      return {};
   for (const auto& [name, rom] : m_map)
      if (name == t)
         return rom;
   // Longest mapping name the table name starts with ("Attack from Mars 3.04" -> "attack from mars")
   const std::pair<std::string, std::string>* best = nullptr;
   for (const auto& m : m_map)
      if (StartsWith(t, m.first) && (!best || m.first.size() > best->first.size()))
         best = &m;
   return best ? best->second : std::string {};
}

} // namespace teensyfx::dof
