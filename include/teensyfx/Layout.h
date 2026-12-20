// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - cabinet layout (cabinet_layout.json): physical LED hardware described once, as named zones.
//
// Coordinates:
//  - Zone space (u, v): normalized 0..1 inside a zone, using DOF's matrix convention:
//    u = left -> right, v = top -> bottom. For playfield strips "top" is the back of the cabinet.
//    A one-column strip has u = 0.5 for all LEDs, and v runs along the strip.
//  - Cabinet space (x, y): normalized 0..1 for the whole cabinet seen from the player:
//    x = left -> right, y = front (player) -> back (backbox). Each zone is placed with a
//    rectangle mapping its (u, v) corners into cabinet space, so effects can sweep across zones.
//
// LED addressing: "first_led" uses DOF's numbering, 1-based and contiguous over the controller
// outputs in order (output 1 LEDs, then output 2 LEDs, ...), exactly like DOF's Cabinet.xml
// FirstLedNumber, so values can be copied from an existing DOF setup.
#pragma once

#include "teensyfx/Color.h"
#include "teensyfx/Json.h"

#include <array>
#include <map>
#include <cstdint>
#include <string>
#include <vector>

namespace teensyfx {

enum class ColorOrder { RGB, RBG, GRB, GBR, BRG, BGR };

bool ParseColorOrder(std::string_view text, ColorOrder& out);
const char* ColorOrderName(ColorOrder order);

// DOF LedStripArrangement, e.g. "TopDownLeftRight", "BottomUpAlternateRightLeft"
struct Arrangement
{
   enum Dir { LeftRight, RightLeft, TopDown, BottomUp };
   Dir primary = LeftRight;   // direction LEDs follow inside a row/column
   Dir secondary = TopDown;   // direction rows/columns follow
   bool alternate = false;    // serpentine: every other row/column is reversed

   static bool Parse(std::string_view text, Arrangement& out);
   [[nodiscard]] std::string ToString() const;
   // Index of the LED at matrix position (x: 0..w-1 left->right, y: 0..h-1 top->bottom), DOF numbering rules
   [[nodiscard]] int XYToLed(int x, int y, int width, int height) const;
   // Matrix position of the i-th LED of the zone (inverse of XYToLed)
   void LedToXY(int ledIndex, int width, int height, int& x, int& y) const;
};

struct Placement
{
   // Cabinet position of zone corners: (u,v)=(0,0) -> (x0,y0), (1,1) -> (x1,y1). Linear in between.
   float x0 = 0.f, y0 = 1.f, x1 = 1.f, y1 = 0.f;
};

struct Zone
{
   std::string id;                 // unique, e.g. "pf_back", "left_rail"
   std::string name;               // display name
   std::vector<std::string> tags;  // logical names packs can target: "matrix", "rails", "left_rail", ...
   int width = 1;                  // DOF convention: a strip is width 1 x height N
   int height = 1;
   int firstLed = 1;               // DOF style 1-based global LED number of the zone's first LED
   Arrangement arrangement;
   ColorOrder colorOrder = ColorOrder::RGB;
   float brightness = 1.f;         // per zone brightness cap (from DOF's Brightness / Linear0To<N> curve): protects the power supply
   Placement placement;

   // Filled by CabinetLayout::Finalize
   int pixelBase = 0;              // index of this zone's first pixel in the layout pixel array

   [[nodiscard]] int PixelCount() const { return width * height; }
   [[nodiscard]] bool IsMatrix() const { return width > 1 && height > 1; }
   [[nodiscard]] bool HasTag(std::string_view tag) const;
};

// Per pixel (one LED) precomputed data, pixel index = zone.pixelBase + y * zone.width + x
struct PixelInfo
{
   uint16_t zone = 0;
   uint16_t px = 0, py = 0;  // matrix position in zone
   float u = 0.f, v = 0.f;   // zone space
   float x = 0.f, y = 0.f;   // cabinet space
   int output = 0;           // controller output (0-based)
   int offset = 0;           // LED offset on that output
};

// Link to DirectOutput table configs (layer 0): which zone is behind each LedWiz equivalent output
struct DofLink
{
   std::string configDir;            // folder of the directoutputconfig<N>.ini files (DOF IniFilesPath)
   struct Device
   {
      int number = 0;                // LedWiz equivalent number (30 = directoutputconfig30.ini)
      std::map<int, std::string> outputs; // LedWiz equivalent output number -> zone id
   };
   std::vector<Device> devices;
   [[nodiscard]] bool Empty() const { return devices.empty(); }
};

// Brightness / color correction of a range of LEDs on one output (panels of another type in a chain)
struct LedCorrection
{
   int output = 0;                 // 0-based controller output
   int first = 0, last = 0;        // 0-based LED offsets on the output, inclusive
   float gain = 1.f;               // brightness factor
   Color rgb { 1.f, 1.f, 1.f };    // per channel factors (tint fix)
};

class CabinetLayout
{
public:
   std::string controllerType = "teensy";
   std::string port;                       // "COM3", "/dev/ttyACM0", empty = not set
   bool dtr = false;
   std::array<int, 8> outputLengths {};    // LEDs per controller output
   std::vector<Zone> zones;
   DofLink dof;                            // optional link to DOF table configs
   std::vector<LedCorrection> corrections; // per LED range brightness / color fixes
   std::string packsFolder;                // TeensyFX files shared by several VPX installs (absolute, or relative to the layout file); empty = none

   bool LoadFile(const std::string& path, std::string& error);
   bool LoadJson(const JsonValue& root, std::string& error);
   [[nodiscard]] std::string ToJson() const;

   // Build a layout from a DOF Cabinet.xml (TeensyStripController + its LedStrip toys)
   static bool ImportDofCabinet(const std::string& cabinetXmlPath, CabinetLayout& out, std::string& error);

   // Validates and computes the pixel tables. Called by LoadJson / ImportDofCabinet.
   bool Finalize(std::string& error);

   [[nodiscard]] int TotalPixels() const { return static_cast<int>(m_pixels.size()); }
   [[nodiscard]] const std::vector<PixelInfo>& Pixels() const { return m_pixels; }
   [[nodiscard]] int FindZone(std::string_view idOrName) const;

   // Resolves zone selectors to zone indices. A selector is a zone id, a tag, "all", "matrix" or "strip".
   // Unknown selectors are reported in `unknown` (may be null).
   [[nodiscard]] std::vector<int> ResolveZones(const std::vector<std::string>& selectors, std::vector<std::string>* unknown = nullptr) const;

private:
   std::vector<PixelInfo> m_pixels;
};

// Converts the composited pixel canvas into per output wire bytes (brightness, gamma, color order)
class ZoneMapper
{
public:
   void Build(const CabinetLayout& layout);
   void SetOutputCurve(float brightness, float gamma);
   void Map(const std::vector<Color>& canvas, std::array<std::vector<uint8_t>, 8>& out) const;

private:
   struct Target { int output; int byteOffset; ColorOrder order; Color trim; };
   std::vector<Target> m_targets;          // per pixel
   std::array<int, 8> m_outputLengths {};
   std::array<uint8_t, 4096> m_lut {};     // linear 0..1 (12 bit) -> output byte
   float m_brightness = -1.f, m_gamma = -1.f;
};

} // namespace teensyfx
