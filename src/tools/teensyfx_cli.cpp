// SPDX-License-Identifier: GPL-3.0-or-later
// teensyfx-cli: hardware probe / test patterns / DOF import / pack validation and preview, without VPX.
#include "teensyfx/Engine.h"
#include "teensyfx/LedFx.h"
#include "teensyfx/Log.h"
#include "teensyfx/SerialPort.h"
#include "teensyfx/TeensyDriver.h"
#include "teensyfx/Util.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <thread>

using namespace teensyfx;

namespace {

int Usage()
{
   std::puts(
      "teensyfx-cli - TeensyFX tools\n"
      "\n"
      "  ports                                   list serial ports\n"
      "  import-dof <Cabinet.xml> [out.json]     make a cabinet_layout.json from a DOF cabinet config\n"
      "  layout <layout.json>                    show a layout summary\n"
      "  validate <file.ledfx.json|layout.json>  check a pack or layout file\n"
      "  probe <layout.json> [--port P]          connect to the Teensy, show its info, clear the LEDs\n"
      "  test <layout.json> <zones|chase|rgb|white> [--seconds N] [--port P]\n"
      "                                          show a test pattern\n"
      "  play <layout.json> <pack.ledfx.json> [--events \"S1@0.5 L45=1@1 L45=0@3\"] [--seconds N] [--dry] [--port P]\n"
      "                                          run a pack with simulated events (KEY@t pulses 100 ms,\n"
      "                                          KEY=v@t sets a value). --dry renders without hardware.\n");
   return 2;
}

std::map<std::string, std::string> Options(int argc, char** argv, int first, std::vector<std::string>& positional)
{
   std::map<std::string, std::string> opts;
   for (int i = first; i < argc; i++)
   {
      const std::string a = argv[i];
      if (a.rfind("--", 0) == 0)
      {
         const std::string key = a.substr(2);
         if (key == "dry")
            opts[key] = "1";
         else if (i + 1 < argc)
            opts[key] = argv[++i];
      }
      else
         positional.push_back(a);
   }
   return opts;
}

bool LoadLayout(const std::string& path, CabinetLayout& layout)
{
   std::string error;
   if (!layout.LoadFile(path, error))
   {
      std::fprintf(stderr, "Layout error: %s\n", error.c_str());
      return false;
   }
   return true;
}

void PrintLayout(const CabinetLayout& l)
{
   std::printf("Controller: %s on %s, outputs:", l.controllerType.c_str(), l.port.empty() ? "(no port)" : l.port.c_str());
   for (int n : l.outputLengths)
      std::printf(" %d", n);
   std::printf("  (%d LEDs mapped)\n", l.TotalPixels());
   for (const Zone& z : l.zones)
   {
      std::string tags;
      for (const auto& t : z.tags)
         tags += (tags.empty() ? "" : ",") + t;
      const PixelInfo& first = l.Pixels()[static_cast<size_t>(z.pixelBase)];
      std::printf("  %-14s %-10s %3dx%-3d LEDs %4d-%-4d %s %-28s tags: %s  (output %d)\n", z.id.c_str(), z.IsMatrix() ? "matrix" : "strip", z.width, z.height, z.firstLed,
         z.firstLed + z.PixelCount() - 1, ColorOrderName(z.colorOrder), z.arrangement.ToString().c_str(), tags.c_str(), first.output + 1);
   }
}

struct ScriptEvent
{
   double t;
   EventKey key;
   int value;
};

bool ParseEvents(const std::string& text, std::vector<ScriptEvent>& out)
{
   for (const std::string& tok : Split(text, ' '))
   {
      if (Trim(tok).empty())
         continue;
      const size_t at = tok.find('@');
      if (at == std::string::npos)
         return false;
      std::string keyPart = tok.substr(0, at);
      const double t = std::atof(tok.substr(at + 1).c_str());
      int value = -1;
      const size_t eq = keyPart.find('=');
      if (eq != std::string::npos)
      {
         value = std::atoi(keyPart.substr(eq + 1).c_str());
         keyPart = keyPart.substr(0, eq);
      }
      const auto key = ParseEventKey(keyPart);
      if (!key)
         return false;
      if (value < 0)
      {
         out.push_back({ t, *key, 1 });
         out.push_back({ t + 0.1, *key, 0 });
      }
      else
         out.push_back({ t, *key, value });
   }
   std::sort(out.begin(), out.end(), [](const ScriptEvent& a, const ScriptEvent& b) { return a.t < b.t; });
   return true;
}

// One line per zone: brightness bar of the zone's pixels along its "auto" axis
void PrintPreview(const CabinetLayout& layout, const std::vector<Color>& canvas, double t)
{
   static const char* ramp = " .:-=+*#%@";
   if (canvas.size() < static_cast<size_t>(layout.TotalPixels()))
      return; // no frame rendered yet
   std::printf("t=%5.2fs\n", t);
   for (size_t zi = 0; zi < layout.zones.size(); zi++)
   {
      const Zone& z = layout.zones[zi];
      constexpr int cols = 60;
      float acc[cols] = {};
      int n[cols] = {};
      for (int i = 0; i < z.PixelCount(); i++)
      {
         const PixelInfo& p = layout.Pixels()[static_cast<size_t>(z.pixelBase + i)];
         const int c = std::clamp(static_cast<int>(AxisValue(Axis::Auto, p, z) * (cols - 1) + 0.5f), 0, cols - 1);
         acc[c] += canvas[static_cast<size_t>(z.pixelBase + i)].Max();
         n[c]++;
      }
      std::string line;
      for (int c = 0; c < cols; c++)
      {
         const float v = n[c] ? std::clamp(acc[c] / n[c], 0.f, 1.f) : 0.f;
         line += ramp[static_cast<int>(v * 9.f + 0.5f)];
      }
      std::printf("  %-12s |%s|\n", z.id.c_str(), line.c_str());
   }
}

} // namespace

int main(int argc, char** argv)
{
   if (argc < 2)
      return Usage();
   const std::string cmd = argv[1];
   std::vector<std::string> pos;
   auto opts = Options(argc, argv, 2, pos);

   if (cmd == "ports")
   {
      for (const std::string& p : SerialPort::Enumerate())
         std::printf("%s\n", p.c_str());
      return 0;
   }

   if (cmd == "import-dof" && !pos.empty())
   {
      CabinetLayout layout;
      std::string error;
      if (!CabinetLayout::ImportDofCabinet(pos[0], layout, error))
      {
         std::fprintf(stderr, "Import failed: %s\n", error.c_str());
         return 1;
      }
      PrintLayout(layout);
      if (pos.size() > 1)
      {
         std::ofstream f(PathFromUtf8(pos[1]), std::ios::binary);
         f << layout.ToJson();
         std::printf("Written %s\n", pos[1].c_str());
      }
      else
         std::printf("\n%s", layout.ToJson().c_str());
      return 0;
   }

   if (cmd == "layout" && !pos.empty())
   {
      CabinetLayout layout;
      if (!LoadLayout(pos[0], layout))
         return 1;
      PrintLayout(layout);
      return 0;
   }

   if (cmd == "validate" && !pos.empty())
   {
      int failures = 0;
      for (const std::string& file : pos)
      {
         JsonValue root;
         JsonError jerr;
         if (!ParseJsonFile(file, root, jerr))
         {
            std::printf("%s: JSON error: %s\n", file.c_str(), jerr.ToString().c_str());
            failures++;
            continue;
         }
         if (root.Has("controller"))
         {
            CabinetLayout layout;
            std::string error;
            if (!layout.LoadJson(root, error))
            {
               std::printf("%s: layout error: %s\n", file.c_str(), error.c_str());
               failures++;
            }
            else
               std::printf("%s: layout OK, %zu zones, %d LEDs\n", file.c_str(), layout.zones.size(), layout.TotalPixels());
            continue;
         }
         LedFxPack pack;
         ParseReport report;
         if (!ParseLedFx(root, pack, report))
         {
            std::printf("%s: ERROR %s\n", file.c_str(), report.error.c_str());
            failures++;
         }
         else
            std::printf("%s: pack '%s' OK, %zu effects\n", file.c_str(), pack.name.c_str(), pack.effects.size());
         for (const std::string& w : report.warnings)
            std::printf("  warning: %s\n", w.c_str());
         if (opts.count("layout") && failures == 0)
         {
            CabinetLayout layout;
            if (LoadLayout(opts["layout"], layout))
            {
               EffectLayer layer("check");
               std::vector<std::string> warnings;
               layer.Load(pack.effects, layout, warnings);
               for (const std::string& w : warnings)
                  std::printf("  on this cabinet: %s\n", w.c_str());
            }
         }
      }
      return failures ? 1 : 0;
   }

   if ((cmd == "probe" || cmd == "test" || cmd == "play") && !pos.empty())
   {
      CabinetLayout layout;
      if (!LoadLayout(pos[0], layout))
         return 1;
      const std::string port = opts.count("port") ? opts["port"] : layout.port;
      if (cmd == "probe")
      {
         TeensyDriver driver;
         if (!driver.Connect(port, layout.outputLengths))
         {
            std::fprintf(stderr, "Probe failed: %s\n", driver.LastError().c_str());
            return 1;
         }
         const auto& info = driver.GetInfo();
         std::printf("Teensy on %s: firmware %d.%d, max %d LEDs per output, stride %d. LEDs cleared.\n", port.c_str(), info.firmwareMajor, info.firmwareMinor, info.maxLedsPerOutput, info.stride);
         driver.Disconnect(true);
         return 0;
      }

      const bool dry = opts.count("dry") > 0;
      const double seconds = opts.count("seconds") ? std::atof(opts["seconds"].c_str()) : (cmd == "test" ? 10.0 : 5.0);
      Engine engine;
      engine.SetNotifier([](const std::string& m) { std::printf("%s\n", m.c_str()); });
      std::vector<ScriptEvent> script;
      if (cmd == "test")
      {
         static const std::map<std::string, int> patterns = { { "zones", 1 }, { "chase", 2 }, { "rgb", 3 }, { "white", 4 } };
         const std::string name = pos.size() > 1 ? pos[1] : "zones";
         if (!patterns.count(name))
            return Usage();
         engine.Settings().testPattern = patterns.at(name);
      }
      else
      {
         if (pos.size() < 2)
            return Usage();
         auto pack = std::make_shared<LedFxPack>();
         ParseReport report;
         if (!LoadLedFxFile(pos[1], *pack, report))
         {
            std::fprintf(stderr, "Pack error: %s\n", report.error.c_str());
            return 1;
         }
         for (const std::string& w : report.warnings)
            std::printf("warning: %s\n", w.c_str());
         engine.SetPack(pack);
         if (opts.count("events") && !ParseEvents(opts["events"], script))
         {
            std::fprintf(stderr, "Bad --events syntax\n");
            return 1;
         }
      }
      if (!engine.Start(layout, port, dry) && !dry)
      {
         std::fprintf(stderr, "Could not connect, see above\n");
         engine.Stop();
         return 1;
      }
      const double t0 = NowSeconds();
      size_t nextEvent = 0;
      double nextPreview = 0.0;
      while (NowSeconds() - t0 < seconds)
      {
         const double t = NowSeconds() - t0;
         while (nextEvent < script.size() && script[nextEvent].t <= t)
         {
            engine.Events().Push(script[nextEvent].key, script[nextEvent].value);
            nextEvent++;
         }
         if (dry && t >= nextPreview)
         {
            PrintPreview(layout, engine.SnapshotCanvas(), t);
            nextPreview += 0.25;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      const EngineStatus st = engine.Status();
      engine.Stop();
      std::printf("Done: %llu frames, %.1f fps, last frame transfer %.2f ms%s\n", static_cast<unsigned long long>(st.frames), st.fps, st.frameMs, dry ? " (dry run)" : "");
      return 0;
   }

   return Usage();
}
