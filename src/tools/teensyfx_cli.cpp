// SPDX-License-Identifier: GPL-3.0-or-later
// teensyfx-cli: hardware probe / test patterns / DOF import / pack validation and preview, without VPX.
#include "teensyfx/DofLoader.h"
#include "teensyfx/Engine.h"
#include "teensyfx/Fallback.h"
#include "teensyfx/LedFx.h"
#include "teensyfx/Log.h"
#include "teensyfx/SerialPort.h"
#include "teensyfx/TeensyDriver.h"
#include "teensyfx/TableMap.h"
#include "teensyfx/AutoPalette.h"
#include "teensyfx/PackUpdater.h"
#include "teensyfx/VpxTable.h"
#include "teensyfx/Util.h"
#include "teensyfx/Dmd.h"

#include "stb_image.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <ctime>
#include <iostream>
#include <map>
#include <set>
#include <thread>
#include <random>
#include <cstring>
#include <cmath>

using namespace teensyfx;

namespace {

std::string HtmlEscape(const std::string& s)
{
   std::string o;
   for (char c : s)
   {
      switch (c)
      {
      case '<': o += "&lt;"; break;
      case '>': o += "&gt;"; break;
      case '&': o += "&amp;"; break;
      case '"': o += "&quot;"; break;
      default: o += c;
      }
   }
   return o;
}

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
      "  test <layout.json> <zones|chase|rgb|white|outputs|blocks|zone-by-zone> [--seconds N] [--port P] [--sweep \"1.6,2,3\"]\n"
      "                                          show a test pattern\n"
      "  play <layout.json> <pack.ledfx.json> [--events \"S1@0.5 L45=1@1 L45=0@3\"] [--seconds N] [--dry] [--port P]\n"
      "                                          run a pack with simulated events (KEY@t pulses 100 ms,\n"
      "                                          KEY=v@t sets a value). --dry renders without hardware\n"
      "                                          (--every S: preview interval, 0.25).\n"
      "  fill <layout.json> <output 1-8|all> [--level 0-255] [--per-output] [--outputs n1,n2,..] [--seconds N] [--port P]\n"
      "                                          light a whole Teensy output in white, bypassing zones\n"
      "                                          (--per-output: one pixel command per output, like DOF)\n"
      "  dof <layout.json> <rom or table name> [--events ...] [--seconds N] [--dry] [--port P]\n"
      "                                          run the table's DOF config effects (layer 0) with simulated events\n"
      "  convert <layout.json> <rom or table>... [--out DIR] [--force] [--seconds N]\n"
      "                                          write a TeensyFX file per table from its DOF config (one \"area\"\n"
      "                                          effect per DOF setting; default DIR: the layout's packs_folder, else packs\n"
      "                                          beside the layout), then\n"
      "                                          check it lights the LEDs like DOF (N s of random events, default 120).\n"
      "                                          An existing file is kept unless --force.\n"
      "  dof-check <layout.json> [rom]           load every table (or one) of the DOF configs and report what\n"
      "                                          TeensyFX can't reproduce\n"
      "  fallback <layout.json> [--events ...] [--seconds N] [--dry] [--port P]\n"
      "                                          run the generic effects (layer 1) alone\n"
      "  fallback --export <file>                write the built-in generic effects pack, to customize it\n"
      "  table-map <table.vpx> [--script]        show where the table's switches, solenoids, lamps and DOF events are\n"
      "  table-map --summary <tables.vpx...>     placed events per table\n"
      "  palette <tables.vpx...> [--html F]      automatic palette of each table from its art (F: swatches page)\n"
      "  dmd <frames.png...> [--ms N] [--mono] [--colorizer]\n"
      "                                          run the DMD analysis on a sequence of pictures (each shown N ms,\n"
      "                                          default 100): reactions and live colors\n"
      "  packs update [--url U] [--cache DIR]    download / update the community packs (default: TeensyFX repository,\n"
      "                                          cache folder next to teensyfx-cli). U may be a local manifest file.\n"
      "  packs list [--cache DIR]                show the downloaded packs\n"
      "  play / dof / fallback options: --rom R (DOF effects of R), --fallback-file F (generic effects pack),\n"
      "    --generic 0-3 (when the generic effects run: off, no pack or DOF, no pack, always),\n"
      "    --table T.vpx (place event effects where the events happen on that table, colors from its art;\n"
      "    --no-auto-colors keeps the default colors), --rgb (preview: color of the brightest LED per zone)\n");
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
         if (key == "dry" || key == "per-output" || key == "summary" || key == "script" || key == "rgb" || key == "no-auto-colors" || key == "force" || key == "mono" || key == "colorizer")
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
void PrintPreview(const CabinetLayout& layout, const std::vector<Color>& canvas, double t, bool rgb = false)
{
   static const char* ramp = " .:-=+*#%@";
   if (canvas.size() < static_cast<size_t>(layout.TotalPixels()))
      return; // no frame rendered yet
   std::printf("t=%5.2fs\n", t);
   for (size_t zi = 0; zi < layout.zones.size(); zi++)
   {
      const Zone& z = layout.zones[zi];
      if (z.IsMatrix() && z.width <= 120 && z.height <= 16)
      {
         // matrices: every pixel, brightest channel
         for (int y = 0; y < z.height; y++)
         {
            std::string line;
            for (int x = 0; x < z.width; x++)
               line += ramp[static_cast<int>(std::clamp(canvas[static_cast<size_t>(z.pixelBase + y * z.width + x)].Max(), 0.f, 1.f) * 9.f + 0.5f)];
            std::printf("  %-12s |%s|\n", y == 0 ? z.id.c_str() : "", line.c_str());
         }
         continue;
      }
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
      std::string brightest;
      if (rgb)
      {
         // the brightest pixel's color, to check effect colors
         Color best;
         for (int i = 0; i < z.PixelCount(); i++)
            if (canvas[static_cast<size_t>(z.pixelBase + i)].Max() > best.Max())
               best = canvas[static_cast<size_t>(z.pixelBase + i)];
         if (best.Max() > 0.02f)
         {
            const Color c = best * (1.f / best.Max());
            char hex[16];
            std::snprintf(hex, sizeof(hex), " #%02x%02x%02x", static_cast<int>(c.r * 255 + 0.5f), static_cast<int>(c.g * 255 + 0.5f), static_cast<int>(c.b * 255 + 0.5f));
            brightest = hex;
         }
      }
      std::printf("  %-12s |%s|%s\n", z.id.c_str(), line.c_str(), brightest.c_str());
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

   if (cmd == "fill" && pos.size() >= 2)
   {
      CabinetLayout layout;
      if (!LoadLayout(pos[0], layout))
         return 1;
      const std::string port = opts.count("port") ? opts["port"] : layout.port;
      if (opts.count("outputs"))
      {
         // Override the LED count of each output, e.g. --outputs 432,144,144,432,432,432,432,432
         layout.outputLengths.fill(0);
         const auto parts = Split(opts["outputs"], ',');
         for (size_t i = 0; i < parts.size() && i < layout.outputLengths.size(); i++)
            layout.outputLengths[i] = std::clamp(std::atoi(parts[i].c_str()), 0, 1100);
      }
      const int which = pos[1] == "all" ? 0 : std::atoi(pos[1].c_str());
      if (pos[1] != "all" && (which < 1 || which > TeensyDriver::kOutputs || layout.outputLengths[static_cast<size_t>(which - 1)] <= 0))
      {
         std::fprintf(stderr, "Output must be 'all' or an output with LEDs in the layout (1-%d)\n", TeensyDriver::kOutputs);
         return 1;
      }
      const int level = std::clamp(opts.count("level") ? std::atoi(opts["level"].c_str()) : 16, 0, 255);
      const double seconds = opts.count("seconds") ? std::atof(opts["seconds"].c_str()) : 5.0;
      TeensyDriver driver;
      driver.SetPerOutputCommands(opts.count("per-output") > 0);
      if (!driver.Connect(port, layout.outputLengths))
      {
         std::fprintf(stderr, "Connect failed: %s\n", driver.LastError().c_str());
         return 1;
      }
      std::array<std::vector<uint8_t>, TeensyDriver::kOutputs> data;
      for (int o = 0; o < TeensyDriver::kOutputs; o++)
      {
         const int len = std::max(0, layout.outputLengths[static_cast<size_t>(o)]);
         data[static_cast<size_t>(o)].assign(static_cast<size_t>(len) * 3, (which == 0 || which == o + 1) ? static_cast<uint8_t>(level) : 0);
      }
      std::printf("Filling %s at level %d for %.0f s (%s)...\n", which ? ("output " + std::to_string(which)).c_str() : "all outputs", level, seconds,
         opts.count("per-output") ? "one command per output" : "single command");
      const bool ok = driver.SendFrame(data, true);
      std::printf("%s\n", ok ? "Frame sent and acknowledged." : ("Send failed: " + driver.LastError()).c_str());
      std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(seconds * 1000)));
      driver.Disconnect(true);
      return ok ? 0 : 1;
   }

   if (cmd == "dof-check" && !pos.empty())
   {
      CabinetLayout layout;
      if (!LoadLayout(pos[0], layout))
         return 1;
      if (layout.dof.Empty())
      {
         std::fprintf(stderr, "The layout has no \"dof\" section (make it again with import-dof)\n");
         return 1;
      }
      std::vector<std::string> roms;
      if (pos.size() > 1)
         roms.push_back(pos[1]);
      else
      {
         std::set<std::string> all;
         for (const auto& dev : layout.dof.devices)
         {
            dof::IniFile ini;
            std::string error;
            if (!ini.Load(PathFromUtf8(layout.dof.configDir) / ("directoutputconfig" + std::to_string(dev.number) + ".ini"), error))
            {
               std::fprintf(stderr, "%s\n", error.c_str());
               continue;
            }
            for (const std::string& r : ini.RomNames())
               all.insert(r);
         }
         roms.assign(all.begin(), all.end());
      }
      dof::ConfigCache cache;
      std::map<std::string, int> warningKinds;
      std::map<std::string, std::string> examples;
      int tables = 0, withEffects = 0, effects = 0, skipped = 0;
      const double t0 = NowSeconds();
      double slowest = 0;
      std::string slowestRom;
      for (const std::string& rom : roms)
      {
         const double s = NowSeconds();
         dof::LegacyResult r = cache.Build(layout.dof, layout, rom, "");
         const double took = NowSeconds() - s;
         if (took > slowest && tables > 0)
         {
            slowest = took;
            slowestRom = rom;
         }
         tables++;
         if (r.runtime)
         {
            withEffects++;
            // run a little to exercise the effects: every element of the table toggles once
            r.runtime->Start(0);
            for (int t = 0; t < 40; t++)
               r.runtime->Update(t * 25.0);
         }
         effects += r.report.effects;
         skipped += r.report.skipped;
         for (const std::string& w : r.report.warnings)
         {
            // group by the text after the setting number
            const size_t c = w.find(": ");
            std::string kind = c == std::string::npos ? w : w.substr(c + 2);
            const size_t q = kind.find('\'');
            if (q != std::string::npos)
               kind = kind.substr(0, q);
            if (warningKinds[kind]++ == 0)
               examples[kind] = rom + ": " + w;
            if (roms.size() == 1)
               std::printf("  %s\n", w.c_str());
         }
         if (roms.size() == 1)
            for (const std::string& line : r.info)
               std::printf("  %s\n", line.c_str());
      }
      std::printf("%d tables, %d with effects on the TeensyFX zones: %d effects, %d settings skipped (%.1f s; slowest %s %.0f ms)\n", tables, withEffects, effects, skipped,
         NowSeconds() - t0, slowestRom.c_str(), slowest * 1000.0);
      for (const auto& [kind, count] : warningKinds)
         std::printf("  %5d x %-40s e.g. %s\n", count, kind.c_str(), examples[kind].c_str());
      return 0;
   }

   if (cmd == "packs" && !pos.empty())
   {
      // community packs cache: next to teensyfx-cli (the plugin folder) unless --cache
      const std::filesystem::path cache = opts.count("cache") ? PathFromUtf8(opts["cache"]) : std::filesystem::absolute(PathFromUtf8(argv[0])).parent_path() / "cache";
      if (pos[0] == "update")
      {
         PackUpdateOptions o;
         o.cacheDir = cache;
         o.force = true;
         if (opts.count("url"))
            o.manifestUrl = opts["url"];
         std::printf("Pack index: %s\nCache: %s\n", o.manifestUrl.c_str(), PathToUtf8(cache).c_str());
         const PackUpdateResult r = UpdatePacks(o);
         for (const std::string& m : r.messages)
            std::printf("  %s\n", m.c_str());
         std::printf("Packs: %s\n", r.Summary().c_str());
         return r.ok ? 0 : 1;
      }
      if (pos[0] == "list")
      {
         int64_t checked = 0;
         const auto packs = ListCachedPacks(cache, &checked);
         std::printf("Cache: %s, %zu pack%s", PathToUtf8(cache).c_str(), packs.size(), packs.size() == 1 ? "" : "s");
         if (checked > 0)
         {
            const std::time_t t = static_cast<std::time_t>(checked);
            char when[32];
            std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M", std::localtime(&t));
            std::printf(", last checked %s", when);
         }
         std::printf("\n");
         for (const CachedPack& p : packs)
            std::printf("  %-20s version %-8s %s\n", p.id.c_str(), p.version.c_str(), p.file.c_str());
         return 0;
      }
      return Usage();
   }

   if (cmd == "palette" && !pos.empty())
   {
      // automatic palette of each table; --html F writes swatches to look at
      static const char* slots[] = { "primary", "secondary", "accent", "highlight", "background" };
      std::string html = "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>TeensyFX automatic palettes</title><style>"
                         "body{font:14px system-ui,sans-serif;background:#111;color:#ddd;margin:24px}td{padding:4px 8px}"
                         ".sw{width:56px;height:28px;border-radius:4px}th{text-align:left;font-weight:600;color:#aaa}</style></head><body>"
                         "<h1>Automatic palettes</h1><table><tr><th>Table</th>";
      for (const char* s : slots)
         html += std::string("<th>") + s + "</th>";
      html += "<th>Source</th></tr>";
      int found = 0, total = 0;
      for (const std::string& file : pos)
      {
         total++;
         VpxTable t;
         std::string error;
         const auto path = PathFromUtf8(file);
         const std::string name = PathToUtf8(path.stem());
         Palette p;
         std::string summary;
         bool ok = false;
         if (!t.Load(path, error, true))
            summary = error;
         else
            ok = TablePalette(path, t, p, summary);
         found += ok ? 1 : 0;
         std::printf("%-60s %s%s\n", name.substr(0, 60).c_str(), ok ? "" : "(defaults) ", summary.c_str());
         html += "<tr><td>" + HtmlEscape(name) + "</td>";
         for (const char* s : slots)
         {
            const Color c = p.Get(s);
            char hex[8];
            std::snprintf(hex, sizeof(hex), "#%02x%02x%02x", static_cast<int>(std::clamp(c.r, 0.f, 1.f) * 255 + 0.5f), static_cast<int>(std::clamp(c.g, 0.f, 1.f) * 255 + 0.5f),
               static_cast<int>(std::clamp(c.b, 0.f, 1.f) * 255 + 0.5f));
            html += std::string("<td><div class=\"sw\" style=\"background:") + hex + (ok ? "" : ";opacity:.25") + "\" title=\"" + hex + "\"></div></td>";
         }
         html += "<td>" + HtmlEscape(summary) + "</td></tr>";
      }
      html += "</table></body></html>";
      std::printf("%d of %d tables got colors from their art\n", found, total);
      if (opts.count("html"))
      {
         std::ofstream out(PathFromUtf8(opts["html"]), std::ios::binary);
         out << html;
         std::printf("Swatches written to %s\n", opts["html"].c_str());
      }
      return 0;
   }

   if (cmd == "dmd" && !pos.empty())
   {
      // feeds pictures as display frames, ticking at 60 Hz like the engine
      const double holdMs = opts.count("ms") ? std::max(1.0, std::atof(opts["ms"].c_str())) : 100.0;
      const bool mono = opts.count("mono") != 0;
      auto hex = [](const Color& c) {
         char b[8];
         std::snprintf(b, sizeof(b), "#%02x%02x%02x", static_cast<int>(std::clamp(c.r, 0.f, 1.f) * 255 + 0.5f), static_cast<int>(std::clamp(c.g, 0.f, 1.f) * 255 + 0.5f),
            static_cast<int>(std::clamp(c.b, 0.f, 1.f) * 255 + 0.5f));
         return std::string(b);
      };
      DmdAnalyzer dmd;
      double now = 0.0;
      unsigned int frameId = 0;
      for (const std::string& file : pos)
      {
         std::ifstream in(PathFromUtf8(file), std::ios::binary);
         const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
         int w = 0, h = 0, n = 0;
         stbi_uc* px = bytes.empty() ? nullptr : stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()), &w, &h, &n, 3);
         if (px == nullptr)
         {
            std::fprintf(stderr, "%s: cannot read the picture\n", file.c_str());
            return 1;
         }
         std::vector<float> lum;
         DmdFrameView view;
         view.width = static_cast<unsigned int>(w);
         view.height = static_cast<unsigned int>(h);
         view.frameId = ++frameId;
         view.sourceId = 1;
         view.colorizer = opts.count("colorizer") != 0;
         if (mono)
         {
            lum.resize(static_cast<size_t>(w) * h);
            for (size_t i = 0; i < lum.size(); i++)
               lum[i] = Color::FromRGB8(px[i * 3], px[i * 3 + 1], px[i * 3 + 2]).Luma();
            view.format = DmdFormat::Lum32F;
            view.data = lum.data();
         }
         else
         {
            view.format = DmdFormat::Srgb888;
            view.data = px;
         }
         std::string reactions;
         const double end = now + holdMs / 1000.0;
         for (; now < end; now += 1.0 / 60.0)
         {
            dmd.Feed(view, now);
            std::vector<std::pair<EventKey, int>> events;
            dmd.Tick(now, events);
            for (const auto& [key, value] : events)
               if (value != 0)
                  reactions += " " + EventKeyName(key) + "(" + std::to_string(value) + ")";
         }
         stbi_image_free(px);
         std::printf("%-32s main %s second %s weight %.2f%s\n", PathToUtf8(PathFromUtf8(file).filename()).substr(0, 32).c_str(), hex(dmd.MainColor()).c_str(),
            hex(dmd.SecondColor()).c_str(), dmd.ColorWeight(), reactions.c_str());
      }
      const DmdStats& s = dmd.Stats();
      std::printf("%llu frames, %llu scene changes, %llu flashes, colors %s\n", static_cast<unsigned long long>(s.frames), static_cast<unsigned long long>(s.scenes),
         static_cast<unsigned long long>(s.flashes), s.colorized ? "used" : "none");
      return 0;
   }

   if (cmd == "table-map" && !pos.empty())
   {
      // one table: every placed event; several: coverage summary per table
      const bool one = pos.size() == 1 && !opts.count("summary");
      for (const std::string& file : pos)
      {
         VpxTable t;
         std::string error;
         if (!t.Load(PathFromUtf8(file), error))
         {
            std::printf("%s\n", error.c_str());
            continue;
         }
         if (opts.count("script"))
         {
            std::fwrite(t.script.data(), 1, t.script.size(), stdout);
            continue;
         }
         TableMap map;
         map.Build(t);
         std::map<char, int> counts;
         for (const auto& [key, p] : map.Points())
            counts[EventKeyType(key)]++;
         if (!one)
         {
            std::printf("%3d W %3d S %3d L %3d E  %s\n", counts['W'], counts['S'], counts['L'], counts['E'], PathToUtf8(PathFromUtf8(file).filename()).c_str());
            continue;
         }
         std::printf("%s: %zu elements, script %zu bytes; placed %d switches, %d solenoids, %d lamps, %d DOF events\n", file.c_str(), t.items.size(), t.script.size(), counts['W'],
            counts['S'], counts['L'], counts['E']);
         std::vector<std::pair<EventKey, const TablePoint*>> sorted;
         for (const auto& [key, p] : map.Points())
            sorted.emplace_back(key, &p);
         std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
            return EventKeyType(a.first) != EventKeyType(b.first) ? EventKeyType(a.first) < EventKeyType(b.first) : EventKeyIndex(a.first) < EventKeyIndex(b.first);
         });
         for (const auto& [key, p] : sorted)
         {
            std::string els;
            for (const std::string& e : p->elements)
               els += (els.empty() ? "" : ", ") + e;
            char col[16] = "       ";
            if (p->hasColor)
               std::snprintf(col, sizeof(col), "#%02x%02x%02x", static_cast<int>(p->color.r * 255 + 0.5f), static_cast<int>(p->color.g * 255 + 0.5f), static_cast<int>(p->color.b * 255 + 0.5f));
            std::printf("  %-5s x %.2f  y %.2f  %s  %s\n", EventKeyName(key).c_str(), p->x, p->y, col, els.c_str());
         }
      }
      return 0;
   }

   if (cmd == "convert" && pos.size() >= 2)
   {
      // A TeensyFX file per table from its DOF config line, checked against DOF frame by frame
      CabinetLayout layout;
      if (!LoadLayout(pos[0], layout))
         return 1;
      // default: the layout's shared packs folder, else "packs" beside the layout
      const std::filesystem::path layoutDir = PathFromUtf8(pos[0]).parent_path();
      const std::filesystem::path outDir = opts.count("out") ? PathFromUtf8(opts["out"])
         : layoutDir / (layout.packsFolder.empty() ? std::filesystem::path("packs") : PathFromUtf8(layout.packsFolder));
      std::error_code ec;
      std::filesystem::create_directories(outDir, ec);
      dof::ConfigCache cache;
      int failed = 0;
      for (size_t i = 1; i < pos.size(); i++)
      {
         const std::string& name = pos[i];
         dof::ConvertResult r;
         std::string error;
         // a name that is no rom is looked up as a table name too (tablemappings.xml)
         bool asTable = false;
         if (!cache.Convert(layout.dof, layout, name, "", r, error))
         {
            std::string error2;
            if (!cache.Convert(layout.dof, layout, "", name, r, error2))
            {
               std::fprintf(stderr, "%s: %s\n", name.c_str(), error.c_str());
               failed++;
               continue;
            }
            asTable = true;
         }
         std::string fileName = r.romName;
         for (char& c : fileName)
            if (std::strchr("<>:\"/\\|?*", c))
               c = '_';
         const std::filesystem::path file = outDir / PathFromUtf8(fileName + ".ledfx.json");
         if (std::filesystem::exists(file, ec) && !opts.count("force"))
            std::printf("%s: %s exists, kept (--force writes it again; your changes would be lost)\n", name.c_str(), PathToUtf8(file).c_str());
         else
         {
            std::ofstream out(file, std::ios::binary);
            out << WriteJson(r.pack, 2);
            if (!out)
            {
               std::fprintf(stderr, "%s: cannot write %s\n", name.c_str(), PathToUtf8(file).c_str());
               failed++;
               continue;
            }
            out.close();
            std::printf("%s: %d area effects -> %s\n", name.c_str(), r.effects, PathToUtf8(file).c_str());
            for (const std::string& n : r.notes)
               std::printf("  note: %s\n", n.c_str());
         }

         // Check: the file must light the LEDs exactly like the DOF config line
         auto pack = std::make_shared<LedFxPack>();
         ParseReport report;
         if (!LoadLedFxFile(PathToUtf8(file), *pack, report))
         {
            std::fprintf(stderr, "  check: the file does not load: %s\n", report.error.c_str());
            failed++;
            continue;
         }
         const dof::LegacyResult a = asTable ? cache.Build(layout.dof, layout, "", name) : cache.Build(layout.dof, layout, name, "");
         const dof::LegacyResult b = cache.Build(layout.dof, layout, "", "", pack.get());
         for (const std::string& w : b.report.warnings)
            std::printf("  file warning: %s\n", w.c_str());
         if (!a.runtime || !b.runtime)
         {
            std::printf("  check: %s\n", !a.runtime ? "no DOF effects to compare with" : "the file gives no effects");
            continue;
         }
         // elements a table can send (a DOF config typo like S-2 never fires)
         std::vector<uint64_t> elements;
         for (uint64_t k : a.runtime->Elements())
            if (static_cast<int>(k & 0xffffffffu) >= 0)
               elements.push_back(k);
         for (uint64_t k : b.runtime->Elements())
            if (static_cast<int>(k & 0xffffffffu) >= 0 && std::find(elements.begin(), elements.end(), k) == elements.end())
               elements.push_back(k);
         std::mt19937 rng(7);
         const double stepMs = 1000.0 / 60.0;
         const int steps = static_cast<int>((opts.count("seconds") ? std::atof(opts["seconds"].c_str()) : 120.0) * 60.0);
         int changes = 0, badFrames = 0, firstBad = -1;
         float maxDiff = 0.f;
         std::vector<float> ra, rb;
         a.runtime->Start(0.0);
         b.runtime->Start(0.0);
         for (int s = 0; s < steps && !elements.empty(); s++)
         {
            const double t = s * stepMs;
            if (rng() % 6 == 0)
            {
               const uint64_t k = elements[rng() % elements.size()];
               const char type = static_cast<char>(k >> 32);
               const int number = static_cast<int>(k & 0xffffffffu);
               const int cur = a.runtime->ElementValue(type, number);
               const int value = rng() % 10 == 0 ? static_cast<int>(rng() % 256) : (cur ? 0 : 1);
               a.runtime->SetElement(type, number, value, t);
               b.runtime->SetElement(type, number, value, t);
               changes++;
            }
            a.runtime->Update(t);
            b.runtime->Update(t);
            float diff = 0.f;
            for (const auto& toy : a.runtime->Toys())
            {
               toy->Composite(ra);
               dof::Toy* other = b.runtime->FindToy(toy->Name());
               if (other)
                  other->Composite(rb);
               else
                  rb.assign(ra.size(), 0.f);
               for (size_t p = 0; p < ra.size() && p < rb.size(); p++)
                  diff = std::max(diff, std::abs(ra[p] - rb[p]));
            }
            if (diff > 0.5f)
            {
               badFrames++;
               if (firstBad < 0)
                  firstBad = s;
            }
            maxDiff = std::max(maxDiff, diff);
         }
         if (badFrames == 0)
            std::printf("  check: same LEDs as DOF in every frame (%d s, %d element changes, %d effects in the file, %d in DOF)\n", steps / 60, changes, b.report.effects,
               a.report.effects);
         else
         {
            std::printf("  check: DIFFERENT from DOF in %d of %d frames (first at %.2f s, largest difference %.0f / 255)\n", badFrames, steps, firstBad / 60.0, maxDiff);
            failed++;
         }
      }
      return failed ? 1 : 0;
   }

   if (cmd == "fallback" && opts.count("export"))
   {
      std::ofstream out(PathFromUtf8(opts["export"]), std::ios::binary);
      out << DefaultFallbackJson();
      if (!out)
      {
         std::fprintf(stderr, "Cannot write %s\n", opts["export"].c_str());
         return 1;
      }
      std::printf("Written %s: edit it and place it next to the plugin as fallback.ledfx.json\n", opts["export"].c_str());
      return 0;
   }

   if ((cmd == "probe" || cmd == "test" || cmd == "play" || cmd == "dof" || cmd == "fallback") && !pos.empty())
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
         static const std::map<std::string, int> patterns = { { "zones", 1 }, { "chase", 2 }, { "rgb", 3 }, { "white", 4 }, { "outputs", 5 }, { "blocks", 6 }, { "zone-by-zone", 7 } };
         const std::string name = pos.size() > 1 ? pos[1] : "zones";
         if (!patterns.count(name))
            return Usage();
         engine.Settings().testPattern = patterns.at(name);
      }
      else
      {
         if (pos.size() < 2 && cmd != "fallback")
            return Usage();
         // Layer 1 like the plugin: --fallback-file or the built-in generic effects, policy from --generic
         {
            auto fallback = std::make_shared<LedFxPack>();
            ParseReport report;
            if (!LoadFallbackPack(opts.count("fallback-file") ? opts["fallback-file"] : "", *fallback, report))
            {
               std::fprintf(stderr, "Generic effects error: %s\n", report.error.c_str());
               return 1;
            }
            for (const std::string& w : report.warnings)
               std::printf("warning: %s\n", w.c_str());
            engine.SetFallback(fallback);
            int mode = cmd == "fallback" ? static_cast<int>(FallbackMode::Always) : static_cast<int>(FallbackMode::NoPackNoDof);
            if (opts.count("generic"))
               mode = std::clamp(std::atoi(opts["generic"].c_str()), 0, 3);
            engine.Settings().fallbackMode = mode;
         }
         std::string rom = opts.count("rom") ? opts["rom"] : "";
         std::shared_ptr<LedFxPack> playPack;
         if (cmd == "dof")
            rom = pos[1];
         else if (cmd == "play")
         {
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
            playPack = pack;
         }
         if (!rom.empty() || (playPack && !playPack->areaEffects.empty()))
         {
            if (layout.dof.Empty() && !rom.empty())
            {
               std::fprintf(stderr, "The layout has no \"dof\" section (make it again with import-dof)\n");
               return 1;
            }
            dof::ConfigCache cache;
            // a name that is no rom is looked up as a table name too (tablemappings.xml)
            dof::LegacyResult r = cache.Build(layout.dof, layout, rom, "", playPack.get());
            if (!r.runtime)
               r = cache.Build(layout.dof, layout, "", rom, playPack.get());
            for (const std::string& line : r.info)
               std::printf("DOF: %s\n", line.c_str());
            for (const std::string& w : r.report.warnings)
               std::printf("DOF warning: %s\n", w.c_str());
            std::printf("DOF: %d effects, %d skipped\n", r.report.effects, r.report.skipped);
            engine.SetLegacy(r.runtime);
         }
         if (opts.count("table"))
         {
            VpxTable t;
            std::string error;
            if (!t.Load(PathFromUtf8(opts["table"]), error, true))
            {
               std::fprintf(stderr, "%s\n", error.c_str());
               return 1;
            }
            auto map = std::make_shared<TableMap>();
            map->Build(t);
            std::printf("Table: %zu events placed\n", map->Points().size());
            engine.SetTableMap(map);
            auto palette = std::make_shared<Palette>();
            std::string summary;
            const bool ok = TablePalette(PathFromUtf8(opts["table"]), t, *palette, summary);
            std::printf("Table colors: %s%s\n", ok ? "" : "none, default colors kept - ", summary.c_str());
            if (ok && !opts.count("no-auto-colors"))
               engine.SetAutoPalette(palette);
         }
         if (opts.count("events") && !ParseEvents(opts["events"], script))
         {
            std::fprintf(stderr, "Bad --events syntax\n");
            return 1;
         }
      }
      if (cmd == "test" && opts.count("sweep"))
      {
         // Tries several gains for the layout's corrections, to find the one that matches the other LEDs
         if (layout.corrections.empty())
         {
            std::fprintf(stderr, "--sweep needs a \"corrections\" section in the layout\n");
            return 1;
         }
         const double step = opts.count("seconds") ? seconds : 5.0;
         for (const std::string& v : Split(opts["sweep"], ','))
         {
            const float gain = static_cast<float>(std::atof(Trim(v).c_str()));
            if (gain <= 0.f)
               continue;
            CabinetLayout tuned = layout;
            for (LedCorrection& c : tuned.corrections)
               c.gain = gain;
            if (!engine.Start(tuned, port, dry) && !dry)
            {
               std::fprintf(stderr, "Could not connect, see above\n");
               engine.Stop();
               return 1;
            }
            std::printf(">>> corrections gain %.2f\n", gain);
            std::fflush(stdout);
            std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(step * 1000)));
         }
         engine.Stop();
         return 0;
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
            PrintPreview(layout, engine.SnapshotCanvas(), t, opts.count("rgb") > 0);
            nextPreview += opts.count("every") ? std::max(0.01, std::atof(opts["every"].c_str())) : 0.25;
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
