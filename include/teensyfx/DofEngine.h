// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - runtime for DOF (DirectOutput) table configs on addressable LED toys (layer 0).
//
// Each config setting becomes the same chain of effects DOF builds (Configurator.SetupTable):
//   trigger -> [full range] -> [invert] -> [delay] -> [extend] -> [min duration] -> [max duration]
//           -> [duration] -> [blink] -> [nested blink] -> [fade] -> matrix effect (color / shift / flicker /
//              plasma / shape / bitmap) writing into a layer of the toy.
// Toy layers are merged by alpha in layer order, like DOF's LedStrip toy.
// Timing runs on the engine clock (milliseconds) with an alarm scheduler. Moving effects are evaluated
// every frame (DOF steps them every 30 ms), which keeps DOF's timing but gives smoother motion.
#pragma once
#include "teensyfx/DofConfig.h"

#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace teensyfx::dof {

struct ElementData
{
   char type = '?';
   int number = 0;
   int value = 0;
};

class Scheduler
{
public:
   using Fn = std::function<void()>;
   void At(double timeMs, Fn fn);
   // Runs the alarms due up to timeMs, in time order (alarms may schedule new ones)
   void RunUntil(double timeMs);
   void Clear();
   [[nodiscard]] double Now() const { return m_now; }
   void SetNow(double t) { m_now = t; }

private:
   struct Alarm { double time; uint64_t seq; Fn fn; };
   struct Later { bool operator()(const Alarm& a, const Alarm& b) const { return a.time != b.time ? a.time > b.time : a.seq > b.seq; } };
   std::vector<Alarm> m_heap;
   uint64_t m_seq = 0;
   double m_now = 0.0;
};

// An addressable LED toy (strip or matrix) with DOF style layers
class Toy
{
public:
   Toy(std::string name, int width, int height) : m_name(std::move(name)), m_width(width), m_height(height) { }
   [[nodiscard]] const std::string& Name() const { return m_name; }
   [[nodiscard]] int Width() const { return m_width; }
   [[nodiscard]] int Height() const { return m_height; }
   std::vector<Rgba8>& Layer(int nr);
   void Set(int layer, int x, int y, Rgba8 c);
   void Clear() { m_layers.clear(); }
   // Merges the layers: result[y * width + x] = r, g, b (0..255)
   void Composite(std::vector<float>& rgb) const;

private:
   std::string m_name;
   int m_width, m_height;
   std::map<int, std::vector<Rgba8>> m_layers;
};

class Runtime;

class Node
{
public:
   virtual ~Node() = default;
   virtual void Trigger(ElementData d) = 0;
   virtual void Tick(double /*nowMs*/) { }
   Node* target = nullptr;
   Runtime* rt = nullptr;

protected:
   void Fire(ElementData d)
   {
      if (target)
         target->Trigger(d);
   }
};

// Everything needed to build the runtime of a table
struct ToyBinding
{
   int ledWizNumber = 0;
   int output = 0;          // LedWiz equivalent output number
   std::string toyName;     // DOF toy name (zone name)
   int width = 1, height = 1;
};

struct BuildReport
{
   int effects = 0;
   int skipped = 0;
   std::vector<std::string> warnings;
};

class Runtime
{
public:
   // Builds the effects of a parsed config line for one LedWiz equivalent
   void Add(int ledWizNumber, const TableConfig& table, const IniFile& ini, const std::vector<ToyBinding>& toys, const ShapeLibrary* shapes,
      const std::filesystem::path& iniDir, BuildReport& report);
   // Builds the effect of one setting on a toy (layer: DOF layer number). bitmapFile: the rom picture for bitmap settings
   // (empty when there is none; bitmapName names it in warnings). Returns false when the setting gives no effect.
   bool AddSetting(const ToyBinding& binding, const Setting& st, int layer, const std::function<bool(const std::string&, Rgba8&)>& resolveColor,
      const ShapeLibrary* shapes, const std::filesystem::path& bitmapFile, const std::string& bitmapName, BuildReport& report, const std::string& label);
   // Starts the table: triggers the static (ON) effects
   void Start(double nowMs);
   // Sets a table element (switch, lamp, solenoid, ...). Effects only fire when the value changes.
   void SetElement(char type, int number, int value, double nowMs);
   // Runs alarms and animations up to nowMs
   void Update(double nowMs);
   [[nodiscard]] const std::vector<std::unique_ptr<Toy>>& Toys() const { return m_toys; }
   [[nodiscard]] Toy* FindToy(const std::string& name) const;
   [[nodiscard]] int ElementValue(char type, int number) const;
   [[nodiscard]] size_t EffectCount() const { return m_chains; }
   // The table elements the effects listen to (ElementKey values), sorted
   [[nodiscard]] std::vector<uint64_t> Elements() const;

   Scheduler& Sched() { return m_scheduler; }
   std::mt19937& Rng() { return m_rng; }
   void RegisterTicker(Node* n) { m_tickers.push_back(n); }

private:
   Node* Own(std::unique_ptr<Node> n);
   Toy* GetToy(const ToyBinding& b);

   std::vector<std::unique_ptr<Node>> m_nodes;
   std::vector<std::unique_ptr<Toy>> m_toys;
   std::vector<Node*> m_tickers;
   std::vector<Node*> m_static;
   std::unordered_map<uint64_t, std::vector<Node*>> m_assigned;   // element -> chain entries
   std::unordered_map<uint64_t, int> m_values;                     // element values
   std::vector<std::pair<std::string, Node*>> m_named;             // $name elements (not driven yet)
   Scheduler m_scheduler;
   std::mt19937 m_rng { 12345 };
   size_t m_chains = 0;
   std::map<std::string, Image> m_bitmaps;                         // rom bitmaps, by path
   friend class BitmapCache;
};

// A DOF color: a name from the ini's colors (ini may be null), or #RRGGBB / #RRGGBBAA
bool ResolveDofColor(const std::string& name, const IniFile* ini, Rgba8& out);
// <rom>.png / .gif in a folder, empty when there is none
std::filesystem::path FindRomBitmap(const std::filesystem::path& dir, const std::string& romName);

constexpr uint64_t ElementKey(char type, int number) { return (static_cast<uint64_t>(static_cast<unsigned char>(type)) << 32) | static_cast<uint32_t>(number); }

// Condition expressions as used by DOF (exprtk subset): numbers, element names (W13, L41, E200...),
// + - * / %, comparisons (= == != <> < <= > >=), and / or / xor / nand / nor / not, parentheses.
class Condition
{
public:
   bool Compile(const std::string& text, std::string& error);
   [[nodiscard]] double Evaluate(const std::function<double(char, int)>& value) const;
   [[nodiscard]] const std::vector<std::pair<char, int>>& Variables() const { return m_vars; }

private:
   struct Tok { enum T { Num, Var, Op, LP, RP, End } t; double num = 0; char type = 0; int index = 0; std::string op; };
   std::vector<Tok> m_rpn;
   std::vector<std::pair<char, int>> m_vars;
};

} // namespace teensyfx::dof
