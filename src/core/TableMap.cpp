// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/TableMap.h"
#include "teensyfx/Util.h"
#include "teensyfx/AutoPalette.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>

namespace teensyfx {

namespace {

// ------------------------------------------------------------------------------------------------
// Minimal VBScript tokenizer: statements (split on new lines and ':'), comments and strings handled

struct Tok
{
   enum Kind { Ident, Number, String, Punct } kind;
   std::string text; // identifiers lower case
   int number = 0;
};
using Statement = std::vector<Tok>;

std::vector<Statement> Tokenize(const std::string& src)
{
   std::vector<Statement> out;
   Statement cur;
   auto flush = [&]() {
      if (!cur.empty())
         out.push_back(std::move(cur));
      cur.clear();
   };
   const size_t n = src.size();
   size_t i = 0;
   while (i < n)
   {
      const char c = src[i];
      if (c == '\n' || c == '\r')
      {
         flush();
         i++;
         continue;
      }
      if (c == ':')
      {
         flush();
         i++;
         continue;
      }
      if (c == '\'')
      {
         while (i < n && src[i] != '\n' && src[i] != '\r')
            i++;
         continue;
      }
      if (c == '_' && (i + 1 >= n || src[i + 1] == '\r' || src[i + 1] == '\n' || src[i + 1] == ' ' || src[i + 1] == '\t'))
      {
         // line continuation: " _" before the end of the line
         size_t j = i + 1;
         while (j < n && (src[j] == ' ' || src[j] == '\t'))
            j++;
         if (j >= n || src[j] == '\n' || src[j] == '\r')
         {
            i = j + 1;
            if (j + 1 < n && src[j] == '\r' && src[j + 1] == '\n')
               i++;
            continue;
         }
      }
      if (c == '"')
      {
         std::string s;
         i++;
         while (i < n && src[i] != '\n' && src[i] != '\r')
         {
            if (src[i] == '"')
            {
               if (i + 1 < n && src[i + 1] == '"')
               {
                  s += '"';
                  i += 2;
                  continue;
               }
               i++;
               break;
            }
            s += src[i++];
         }
         cur.push_back({ Tok::String, s });
         continue;
      }
      if (std::isalpha(static_cast<unsigned char>(c)) || c == '_')
      {
         size_t j = i;
         while (j < n && (std::isalnum(static_cast<unsigned char>(src[j])) || src[j] == '_'))
            j++;
         std::string w = ToLower(src.substr(i, j - i));
         i = j;
         if (w == "rem" && cur.empty())
         {
            while (i < n && src[i] != '\n' && src[i] != '\r')
               i++;
            continue;
         }
         cur.push_back({ Tok::Ident, std::move(w) });
         continue;
      }
      if (std::isdigit(static_cast<unsigned char>(c)))
      {
         size_t j = i;
         while (j < n && std::isdigit(static_cast<unsigned char>(src[j])))
            j++;
         Tok t { Tok::Number, src.substr(i, j - i) };
         t.number = std::atoi(t.text.c_str());
         // skip decimals (positions, volumes): they are no element numbers
         if (j < n && src[j] == '.' && j + 1 < n && std::isdigit(static_cast<unsigned char>(src[j + 1])))
         {
            j++;
            while (j < n && std::isdigit(static_cast<unsigned char>(src[j])))
               j++;
            t.number = -1;
         }
         cur.push_back(t);
         i = j;
         continue;
      }
      if (c == ' ' || c == '\t' || c == '\r')
      {
         i++;
         continue;
      }
      cur.push_back({ Tok::Punct, std::string(1, c) });
      i++;
   }
   flush();
   return out;
}

bool Is(const Statement& s, size_t i, const char* text) { return i < s.size() && s[i].kind != Tok::String && s[i].text == text; }

// Element event handlers that happen at the element's place (not timers)
bool IsPlaceEvent(const std::string& ev)
{
   static const std::set<std::string> events = { "hit", "unhit", "slingshot", "spin", "dropped", "raised", "collide" };
   return events.count(ev) > 0;
}

// Splits "name123x" into "name" and 123 (suffix letters allowed); false if no number
bool NameNumber(const std::string& lowerName, const std::string& prefix, int& number)
{
   if (lowerName.size() <= prefix.size() || lowerName.compare(0, prefix.size(), prefix) != 0)
      return false;
   size_t i = prefix.size(), j = i;
   while (j < lowerName.size() && std::isdigit(static_cast<unsigned char>(lowerName[j])))
      j++;
   if (j == i || j - i > 3)
      return false;
   for (size_t k = j; k < lowerName.size(); k++)
      if (!std::isalpha(static_cast<unsigned char>(lowerName[k])))
         return false;
   if (lowerName.size() - j > 1)
      return false;
   number = std::atoi(lowerName.substr(i, j - i).c_str());
   return number > 0;
}

} // namespace

void TableMap::Add(char type, int number, const VpxTable& table, const VpxItem& item)
{
   float x, y;
   if (number <= 0 || !table.Normalized(item, x, y))
      return;
   Acc& a = m_acc[MakeEventKey(type, number)];
   for (const std::string& e : a.elements)
      if (IEquals(e, item.name))
         return;
   a.sx += x;
   a.sy += y;
   a.n++;
   a.elements.push_back(item.name);
   if (item.hasColor)
   {
      float h, s, v;
      item.color.ToHSV(h, s, v);
      const bool warmWhite = h >= 0.04f && h <= 0.13f && s < 0.65f; // incandescent bulb tints (2700-4000 K)
      if (s >= 0.4f && v > 0.05f && !warmWhite) // white, warm white and black lights say nothing
      {
         a.color = a.color + item.color * (1.f / v);
         a.colors++;
      }
   }
}

void TableMap::Build(const VpxTable& table)
{
   m_acc.clear();
   m_points.clear();
   const std::vector<Statement> statements = Tokenize(table.script);

   // Pass 1: subs, constants
   std::map<std::string, std::vector<size_t>> subs; // lower name -> statement indices
   std::map<std::string, int> consts;
   {
      std::string current;
      for (size_t si = 0; si < statements.size(); si++)
      {
         const Statement& s = statements[si];
         size_t k = 0;
         if (Is(s, 0, "public") || Is(s, 0, "private"))
            k = 1;
         if ((Is(s, k, "sub") || Is(s, k, "function")) && k + 1 < s.size() && s[k + 1].kind == Tok::Ident)
         {
            current = s[k + 1].text;
            continue;
         }
         if (Is(s, 0, "end") && (Is(s, 1, "sub") || Is(s, 1, "function")))
         {
            current.clear();
            continue;
         }
         if (!current.empty())
            subs[current].push_back(si);
         if (Is(s, k, "const"))
         {
            for (size_t i = k + 1; i + 2 < s.size(); i++)
               if (s[i].kind == Tok::Ident && Is(s, i + 1, "=") && s[i + 2].kind == Tok::Number && s[i + 2].number >= 0)
                  consts[s[i].text] = s[i + 2].number;
         }
      }
   }
   auto num = [&](const Statement& s, size_t i) -> int {
      if (i >= s.size())
         return -1;
      if (s[i].kind == Tok::Number)
         return s[i].number;
      if (s[i].kind == Tok::Ident)
      {
         const auto it = consts.find(s[i].text);
         return it == consts.end() ? -1 : it->second;
      }
      return -1;
   };
   auto numAfter = [&](const Statement& s, size_t i) { return Is(s, i, "(") ? num(s, i + 1) : num(s, i); };
   auto elem = [&](const Tok& t) -> const VpxItem* {
      if (t.kind != Tok::Ident)
         return nullptr;
      const VpxItem* it = table.Find(t.text);
      return it && it->hasPos ? it : nullptr;
   };
   // elements in "Array(a, b)" or a single name at i
   auto elemsAt = [&](const Statement& s, size_t i) {
      std::vector<const VpxItem*> out;
      if (Is(s, i, "array") && Is(s, i + 1, "("))
      {
         for (size_t j = i + 2; j < s.size() && !Is(s, j, ")"); j++)
            if (const VpxItem* e = elem(s[j]))
               out.push_back(e);
      }
      else if (i < s.size())
      {
         if (const VpxItem* e = elem(s[i]))
            out.push_back(e);
      }
      return out;
   };

   // Pass 2: patterns
   std::map<std::string, const VpxItem*> stackElement;      // ball stack variable -> its kicker / saucer
   std::map<std::string, std::vector<int>> stackSwitches;    // ball stack variable -> switches of .InitSw
   std::map<int, std::string> solCallbacks;
   std::vector<std::pair<int, std::vector<const VpxItem*>>> lights;
   std::string current;
   const VpxItem* context = nullptr; // element of the current "Element_Hit" style handler
   for (const Statement& s : statements)
   {
      size_t k = 0;
      if (Is(s, 0, "public") || Is(s, 0, "private"))
         k = 1;
      if ((Is(s, k, "sub") || Is(s, k, "function")) && k + 1 < s.size() && s[k + 1].kind == Tok::Ident)
      {
         current = s[k + 1].text;
         context = nullptr;
         const size_t us = current.rfind('_');
         if (us != std::string::npos && IsPlaceEvent(current.substr(us + 1)))
         {
            const VpxItem* e = table.Find(current.substr(0, us));
            if (e && e->hasPos)
               context = e;
         }
         continue;
      }
      if (Is(s, 0, "end") && (Is(s, 1, "sub") || Is(s, 1, "function")))
      {
         current.clear();
         context = nullptr;
         continue;
      }
      for (size_t i = 0; i < s.size(); i++)
      {
         if (s[i].kind != Tok::Ident)
            continue;
         const std::string& w = s[i].text;
         // Switches and DOF / B2S events, placed at the handler's element
         int n = -1;
         char type = 0;
         if (w == "controller" && Is(s, i + 1, ".") && Is(s, i + 2, "switch") && Is(s, i + 3, "("))
         {
            n = num(s, i + 4);
            type = 'W';
         }
         else if (w == "pulsesw" || w == "pulseswitch" || w == "dthit" || w == "sthit" || w == "dthitx")
         {
            n = numAfter(s, i + 1);
            type = 'W';
         }
         else if ((w == "dof" || w == "b2ssetdata") && !(i > 0 && Is(s, i - 1, "sub")))
         {
            n = numAfter(s, i + 1);
            type = 'E';
         }
         if (type != 0 && n > 0)
         {
            if (context)
               Add(type, n, table, *context);
            continue;
         }
         // Solenoid callbacks
         if ((w == "solcallback" || w == "solmodcallback") && Is(s, i + 1, "(") && Is(s, i + 3, ")") && Is(s, i + 4, "=") && i + 5 < s.size() && s[i + 5].kind == Tok::String)
         {
            const int sol = num(s, i + 2);
            if (sol > 0)
               solCallbacks[sol] = s[i + 5].text;
            continue;
         }
         // Lamps: Set Lights(23) = l23 / Lights(23) = Array(l23, l23a)
         if (w == "lights" && Is(s, i + 1, "(") && Is(s, i + 3, ")") && Is(s, i + 4, "="))
         {
            const int lamp = num(s, i + 2);
            if (lamp > 0)
               lights.emplace_back(lamp, elemsAt(s, i + 5));
            continue;
         }
         // Ball stacks / kickers: bsL.InitSaucer sw36, 36 / bsL.InitKick sw36 / bsL.InitSw 0, 36, 37
         if (Is(s, i + 1, ".") && i + 2 < s.size())
         {
            const std::string& m = s[i + 2].text;
            if ((m == "initsaucer" || m == "initkick" || m == "initexit" || m == "initkicker") && i + 3 < s.size())
            {
               if (const VpxItem* e = elem(s[i + 3]))
               {
                  stackElement.emplace(w, e);
                  if (Is(s, i + 4, ","))
                  {
                     const int sw = num(s, i + 5);
                     if (sw > 0)
                        Add('W', sw, table, *e);
                  }
               }
            }
            else if (m == "initsw")
            {
               for (size_t j = i + 3; j < s.size(); j++)
                  if (s[j].kind == Tok::Number && s[j].number > 0)
                     stackSwitches[w].push_back(s[j].number);
            }
            else if (m == "initdrop" && Is(s, i + 3, "array"))
            {
               // InitDrop Array(sw1, sw2), Array(1, 2)
               std::vector<const VpxItem*> els;
               size_t j = i + 5;
               for (; j < s.size() && !Is(s, j, ")"); j++)
                  if (!Is(s, j, ","))
                     els.push_back(elem(s[j]));
               if (Is(s, j + 1, ",") && Is(s, j + 2, "array") && Is(s, j + 3, "("))
               {
                  size_t idx = 0;
                  for (size_t q = j + 4; q < s.size() && !Is(s, q, ")"); q++)
                  {
                     if (Is(s, q, ","))
                        continue;
                     const int sw = num(s, q);
                     if (idx < els.size() && els[idx] && sw > 0)
                        Add('W', sw, table, *els[idx]);
                     idx++;
                  }
               }
            }
         }
      }
   }
   for (const auto& [var, sws] : stackSwitches)
   {
      const auto it = stackElement.find(var);
      if (it != stackElement.end())
         for (int sw : sws)
            Add('W', sw, table, *it->second);
   }
   for (const auto& [lamp, els] : lights)
      for (const VpxItem* e : els)
         Add('L', lamp, table, *e);

   // Solenoids: elements named in the callback ("vpmFlasher f17,", "bsL.SolOut"), else in the callback sub
   auto elementsOfSub = [&](const std::string& name, std::vector<const VpxItem*>& out) {
      const auto it = subs.find(name);
      if (it == subs.end())
         return;
      for (size_t si : it->second)
         for (const Tok& t : statements[si])
            if (const VpxItem* e = elem(t))
               out.push_back(e);
   };
   std::set<int> solMapped;
   for (const auto& [sol, cb] : solCallbacks)
   {
      const std::vector<Statement> ts = Tokenize(cb);
      if (ts.empty())
         continue;
      std::vector<const VpxItem*> els;
      const Statement& s = ts.front();
      for (size_t i = 0; i < s.size(); i++)
      {
         if (const VpxItem* e = elem(s[i]))
            els.push_back(e);
         else if (s[i].kind == Tok::Ident && Is(s, i + 1, "."))
         {
            const auto st = stackElement.find(s[i].text);
            if (st != stackElement.end())
               els.push_back(st->second);
         }
      }
      if (els.empty() && s.front().kind == Tok::Ident)
         elementsOfSub(s.front().text, els);
      if (els.empty())
         continue;
      // only localized callbacks: a sub driving elements all over the table has no single place
      float x0 = 2, x1 = -1, y0 = 2, y1 = -1;
      for (const VpxItem* e : els)
      {
         float x, y;
         if (table.Normalized(*e, x, y))
         {
            x0 = std::min(x0, x), x1 = std::max(x1, x);
            y0 = std::min(y0, y), y1 = std::max(y1, y);
         }
      }
      if (x1 < x0 || std::hypot(x1 - x0, y1 - y0) > 0.35f)
         continue;
      for (const VpxItem* e : els)
         Add('S', sol, table, *e);
      solMapped.insert(sol);
   }

   // Naming conventions, for numbers the script did not place
   const bool mapLights = table.script.find("vpmMapLights") != std::string::npos || ToLower(table.script).find("vpmmaplights") != std::string::npos;
   std::set<EventKey> scripted;
   for (const auto& [key, acc] : m_acc)
      scripted.insert(key);
   for (const VpxItem& item : table.items)
   {
      if (!item.hasPos)
         continue;
      const std::string lower = ToLower(item.name);
      int n = 0;
      const auto type = static_cast<VpxItemType>(item.type);
      if (NameNumber(lower, "sw", n) && !scripted.count(MakeEventKey('W', n)))
         Add('W', n, table, item);
      else if ((type == VpxItemType::Light || type == VpxItemType::Flasher) && NameNumber(lower, "l", n) && !scripted.count(MakeEventKey('L', n)))
         Add('L', n, table, item);
      else if ((type == VpxItemType::Light || type == VpxItemType::Flasher || type == VpxItemType::Primitive)
         && (NameNumber(lower, "f", n) || NameNumber(lower, "flasher", n) || NameNumber(lower, "flash", n)) && n < 100 && !solMapped.count(n))
         Add('S', n, table, item);
      if (mapLights && type == VpxItemType::Light && item.timerInterval > 0 && item.timerInterval < 200 && item.timerInterval != 100
         && !scripted.count(MakeEventKey('L', item.timerInterval)))
         Add('L', item.timerInterval, table, item);
   }

   for (const auto& [key, a] : m_acc)
   {
      if (a.n == 0)
         continue;
      TablePoint p;
      p.x = a.sx / a.n;
      p.y = a.sy / a.n;
      p.elements = a.elements;
      if (a.colors > 0)
      {
         p.hasColor = true;
         p.color = LedColor(a.color * (1.f / static_cast<float>(a.colors)), 0.f);
      }
      m_points.emplace(key, std::move(p));
   }
}

const TablePoint* TableMap::Find(EventKey key) const
{
   const auto it = m_points.find(key);
   return it == m_points.end() ? nullptr : &it->second;
}

} // namespace teensyfx
