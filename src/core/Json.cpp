// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Json.h"
#include "teensyfx/Util.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace teensyfx {

bool JsonValue::Has(std::string_view key) const
{
   if (m_type != Type::Object)
      return false;
   for (const auto& [k, v] : m_object)
      if (k == key)
         return true;
   return false;
}

const JsonValue& JsonValue::operator[](std::string_view key) const
{
   if (m_type == Type::Object)
      for (const auto& [k, v] : m_object)
         if (k == key)
            return v;
   return Null();
}

void JsonValue::Set(std::string key, JsonValue v)
{
   for (auto& [k, existing] : m_object)
      if (k == key)
      {
         existing = std::move(v);
         return;
      }
   m_object.emplace_back(std::move(key), std::move(v));
}

std::string JsonError::ToString() const
{
   return message + " (line " + std::to_string(line) + ", column " + std::to_string(column) + ")";
}

namespace {

class Parser
{
public:
   explicit Parser(std::string_view text) : m_text(text) { }

   bool Parse(JsonValue& out, JsonError& error)
   {
      SkipWs();
      if (!ParseValue(out, 0))
      {
         Report(error);
         return false;
      }
      SkipWs();
      if (m_pos != m_text.size())
      {
         m_error = "unexpected content after the JSON value";
         Report(error);
         return false;
      }
      return true;
   }

private:
   void Report(JsonError& error) const
   {
      error.message = m_error;
      error.line = 1;
      error.column = 1;
      for (size_t i = 0; i < m_errorPos && i < m_text.size(); i++)
      {
         if (m_text[i] == '\n') { error.line++; error.column = 1; }
         else error.column++;
      }
   }

   bool Fail(const std::string& msg)
   {
      if (m_error.empty())
      {
         m_error = msg;
         m_errorPos = m_pos;
      }
      return false;
   }

   void SkipWs()
   {
      while (m_pos < m_text.size())
      {
         const char c = m_text[m_pos];
         if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            m_pos++;
         else if (c == '/' && m_pos + 1 < m_text.size() && m_text[m_pos + 1] == '/')
         {
            while (m_pos < m_text.size() && m_text[m_pos] != '\n') m_pos++;
         }
         else if (c == '/' && m_pos + 1 < m_text.size() && m_text[m_pos + 1] == '*')
         {
            m_pos += 2;
            while (m_pos + 1 < m_text.size() && !(m_text[m_pos] == '*' && m_text[m_pos + 1] == '/')) m_pos++;
            m_pos = std::min(m_pos + 2, m_text.size());
         }
         else if (static_cast<unsigned char>(c) == 0xEF && m_pos + 2 < m_text.size() && m_pos == 0) // UTF-8 BOM
            m_pos += 3;
         else
            break;
      }
   }

   bool ParseValue(JsonValue& out, int depth)
   {
      if (depth > 64)
         return Fail("nesting too deep");
      if (m_pos >= m_text.size())
         return Fail("unexpected end of file");
      const char c = m_text[m_pos];
      if (c == '{') return ParseObject(out, depth);
      if (c == '[') return ParseArray(out, depth);
      if (c == '"')
      {
         std::string s;
         if (!ParseString(s)) return false;
         out = JsonValue::MakeString(std::move(s));
         return true;
      }
      if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(out);
      if (m_text.substr(m_pos, 4) == "true") { m_pos += 4; out = JsonValue::MakeBool(true); return true; }
      if (m_text.substr(m_pos, 5) == "false") { m_pos += 5; out = JsonValue::MakeBool(false); return true; }
      if (m_text.substr(m_pos, 4) == "null") { m_pos += 4; out = JsonValue(); return true; }
      return Fail(std::string("unexpected character '") + c + "'");
   }

   bool ParseObject(JsonValue& out, int depth)
   {
      out = JsonValue::MakeObject();
      m_pos++; // {
      SkipWs();
      if (m_pos < m_text.size() && m_text[m_pos] == '}') { m_pos++; return true; }
      while (true)
      {
         SkipWs();
         if (m_pos < m_text.size() && m_text[m_pos] == '}') { m_pos++; return true; } // trailing comma
         if (m_pos >= m_text.size() || m_text[m_pos] != '"')
            return Fail("expected a quoted key");
         std::string key;
         if (!ParseString(key)) return false;
         SkipWs();
         if (m_pos >= m_text.size() || m_text[m_pos] != ':')
            return Fail("expected ':' after key \"" + key + "\"");
         m_pos++;
         SkipWs();
         JsonValue v;
         if (!ParseValue(v, depth + 1)) return false;
         out.Set(std::move(key), std::move(v));
         SkipWs();
         if (m_pos < m_text.size() && m_text[m_pos] == ',') { m_pos++; continue; }
         if (m_pos < m_text.size() && m_text[m_pos] == '}') { m_pos++; return true; }
         return Fail("expected ',' or '}' in object");
      }
   }

   bool ParseArray(JsonValue& out, int depth)
   {
      out = JsonValue::MakeArray();
      m_pos++; // [
      SkipWs();
      if (m_pos < m_text.size() && m_text[m_pos] == ']') { m_pos++; return true; }
      while (true)
      {
         SkipWs();
         if (m_pos < m_text.size() && m_text[m_pos] == ']') { m_pos++; return true; } // trailing comma
         JsonValue v;
         if (!ParseValue(v, depth + 1)) return false;
         out.Push(std::move(v));
         SkipWs();
         if (m_pos < m_text.size() && m_text[m_pos] == ',') { m_pos++; continue; }
         if (m_pos < m_text.size() && m_text[m_pos] == ']') { m_pos++; return true; }
         return Fail("expected ',' or ']' in array");
      }
   }

   static void AppendUtf8(std::string& s, uint32_t cp)
   {
      if (cp < 0x80) s += static_cast<char>(cp);
      else if (cp < 0x800) { s += static_cast<char>(0xC0 | (cp >> 6)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
      else if (cp < 0x10000) { s += static_cast<char>(0xE0 | (cp >> 12)); s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
      else { s += static_cast<char>(0xF0 | (cp >> 18)); s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
   }

   bool ParseHex4(uint32_t& v)
   {
      if (m_pos + 4 > m_text.size()) return Fail("bad \\u escape");
      v = 0;
      for (int i = 0; i < 4; i++)
      {
         const char c = m_text[m_pos++];
         v <<= 4;
         if (c >= '0' && c <= '9') v |= c - '0';
         else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
         else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
         else return Fail("bad \\u escape");
      }
      return true;
   }

   bool ParseString(std::string& s)
   {
      m_pos++; // "
      while (m_pos < m_text.size())
      {
         const char c = m_text[m_pos++];
         if (c == '"') return true;
         if (c == '\\')
         {
            if (m_pos >= m_text.size()) break;
            const char e = m_text[m_pos++];
            switch (e)
            {
            case '"': s += '"'; break;
            case '\\': s += '\\'; break;
            case '/': s += '/'; break;
            case 'b': s += '\b'; break;
            case 'f': s += '\f'; break;
            case 'n': s += '\n'; break;
            case 'r': s += '\r'; break;
            case 't': s += '\t'; break;
            case 'u':
            {
               uint32_t cp = 0;
               if (!ParseHex4(cp)) return false;
               if (cp >= 0xD800 && cp <= 0xDBFF && m_pos + 6 <= m_text.size() && m_text[m_pos] == '\\' && m_text[m_pos + 1] == 'u')
               {
                  m_pos += 2;
                  uint32_t lo = 0;
                  if (!ParseHex4(lo)) return false;
                  cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
               }
               AppendUtf8(s, cp);
               break;
            }
            default: return Fail("bad escape sequence");
            }
         }
         else if (static_cast<unsigned char>(c) < 0x20)
            return Fail("control character in string");
         else
            s += c;
      }
      return Fail("unterminated string");
   }

   bool ParseNumber(JsonValue& out)
   {
      const size_t start = m_pos;
      if (m_text[m_pos] == '-') m_pos++;
      while (m_pos < m_text.size() && (std::isdigit(static_cast<unsigned char>(m_text[m_pos])) || m_text[m_pos] == '.' || m_text[m_pos] == 'e' || m_text[m_pos] == 'E' || m_text[m_pos] == '+' || m_text[m_pos] == '-'))
         m_pos++;
      const std::string num(m_text.substr(start, m_pos - start));
      char* end = nullptr;
      const double d = std::strtod(num.c_str(), &end);
      if (end == num.c_str() || *end != '\0')
      {
         m_pos = start;
         return Fail("bad number '" + num + "'");
      }
      out = JsonValue::MakeNumber(d);
      return true;
   }

   std::string_view m_text;
   size_t m_pos = 0;
   std::string m_error;
   size_t m_errorPos = 0;
};

} // namespace

bool ParseJson(std::string_view text, JsonValue& out, JsonError& error)
{
   Parser p(text);
   return p.Parse(out, error);
}

bool ParseJsonFile(const std::string& path, JsonValue& out, JsonError& error)
{
   std::ifstream f(PathFromUtf8(path), std::ios::binary);
   if (!f)
   {
      error.message = "cannot open file " + path;
      return false;
   }
   std::stringstream ss;
   ss << f.rdbuf();
   return ParseJson(ss.str(), out, error);
}

} // namespace teensyfx
