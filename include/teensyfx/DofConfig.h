// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - reader for DirectOutput (DOF) table configs: directoutputconfig<N>.ini (made by the DOF Config
// Tool), DirectOutputShapes.xml / .png and tablemappings.xml.
//
// The parsing rules follow DirectOutput / libdof (TableConfigSetting, LedControlConfig, TableConfigColumnList)
// so that a config line means exactly what it means for DOF.
#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace teensyfx::dof {

struct Rgba8
{
   uint8_t r = 0, g = 0, b = 0, a = 0;
};

// One effect definition of a column ("W36 Green AT0 AH100 AL50 AW50 ASDR AS700 BLINK 190 ...")
struct Setting
{
   enum class Control { Controlled, FixedOn, FixedOff, Condition };
   Control control = Control::Controlled;
   std::string trigger;         // "W45|W46|W47" (upper case)
   std::string condition;       // "(W13=1 AND L41=1)" for Control::Condition
   std::string colorName;       // name or "#RRGGBB[AA]" (upper case)
   std::string colorName2;      // plasma second color (APC)
   std::string shapeName;       // SHP
   int durationMs = -1;
   int minDurationMs = 0;
   int maxDurationMs = 0;
   int extDurationMs = 0;
   int intensity = 255;
   int fadeUpMs = 0;
   int fadeDownMs = 0;
   int blink = 0;               // -1 = endless, >0 = number of blinks
   int blinkIntervalMs = 0;
   int blinkPulseWidth = 50;
   int blinkIntervalMsNested = 0;
   int blinkPulseWidthNested = 50;
   int blinkLow = 0;
   bool invert = false;
   bool noBool = false;
   int waitMs = 0;
   int layer = -1;              // -1 = not set (DOF then uses the setting number)
   // Area (matrix / strip) parameters, percent of the toy
   bool isArea = false;
   int areaLeft = 0, areaTop = 0, areaWidth = 100, areaHeight = 100;
   int areaSpeed = 100;
   int areaAcceleration = 0;
   int flickerDensity = 0, flickerMinMs = 0, flickerMaxMs = 0, flickerFadeMs = 0;
   char areaDirection = 'L';
   bool hasAreaDirection = false;
   // Bitmaps (rom images) and plasma
   bool isBitmap = false;
   int bitmapTop = 0, bitmapLeft = 0, bitmapWidth = -1, bitmapHeight = -1, bitmapFrame = 0;
   int animStepSize = 1, animStepCount = 0, animFrameMs = 30;
   char animDirection = 'F', animBehaviour = 'L';
   bool isPlasma = false;
   int plasmaSpeed = 100, plasmaDensity = 100;

   [[nodiscard]] bool HasColor() const { return !colorName.empty(); }
};

struct Column
{
   int number = 0;              // 1 based column of the config line
   int firstOutput = 1;         // first LedWiz equivalent output used by the column
   std::vector<Setting> settings;
   std::vector<std::string> errors;
   [[nodiscard]] bool IsArea() const;
   [[nodiscard]] int RequiredOutputs() const;
};

struct TableConfig
{
   std::string romName;         // short name as written in the ini ("afm")
   std::vector<Column> columns;
};

// Parses one setting. Returns false (with an error) for settings DOF rejects too.
bool ParseSetting(const std::string& text, Setting& out, std::string& error);

// One directoutputconfig<N>.ini. Table lines are kept as text and parsed on demand.
class IniFile
{
public:
   bool Load(const std::filesystem::path& path, std::string& error);
   [[nodiscard]] const std::string& Version() const { return m_version; }
   [[nodiscard]] size_t TableCount() const { return m_lines.size(); }
   // Finds the config line of a rom the way DOF does: exact name, then "<name>_" prefix, then any prefix.
   // matchLevel: 0 = none, 1 = exact, 2 = name_ prefix, 3 = prefix
   [[nodiscard]] const std::string* FindLine(const std::string& rom, int& matchLevel) const;
   // Parses a config line (variables resolved, columns split)
   bool ParseTable(const std::string& line, TableConfig& out) const;
   [[nodiscard]] bool FindColor(const std::string& name, Rgba8& out) const;
   [[nodiscard]] std::vector<std::string> RomNames() const;

private:
   std::string m_version;
   std::vector<std::pair<std::string, std::string>> m_variables;                 // [Variables DOF], file order
   std::unordered_map<std::string, std::vector<std::pair<std::string, std::string>>> m_tableVariables; // rom (upper) -> vars
   std::unordered_map<std::string, Rgba8> m_colors;                               // lower case name
   std::vector<std::pair<std::string, std::string>> m_lines;                      // rom (upper), full line
};

// Bitmap with frames (PNG / GIF), RGBA
struct Image
{
   int width = 0, height = 0;
   std::vector<std::vector<Rgba8>> frames;
   bool Load(const std::filesystem::path& path, std::string& error);
   [[nodiscard]] Rgba8 Pixel(int frame, int x, int y) const;
   // DOF FastBitmap.GetClip (BlendPixels): area average of the source rectangle scaled to w x h; result[x][y]
   [[nodiscard]] std::vector<std::vector<Rgba8>> Clip(int frame, int resultWidth, int resultHeight, int left, int top, int width, int height) const;
};

struct Shape
{
   std::string name;
   int frame = 0, left = 0, top = 0, width = -1, height = -1;
   bool animated = false;
   int animFrameCount = 1, animStepSize = 1, animFrameMs = 30;
   char animDirection = 'F', animBehaviour = 'L';
};

class ShapeLibrary
{
public:
   bool Load(const std::filesystem::path& xmlPath, std::string& error);
   [[nodiscard]] const Shape* Find(const std::string& name) const;
   [[nodiscard]] const Image* Bitmap() const { return m_image.width > 0 ? &m_image : nullptr; }
   [[nodiscard]] size_t Count() const { return m_shapes.size(); }

private:
   std::unordered_map<std::string, Shape> m_shapes; // lower case name
   Image m_image;
};

// tablemappings.xml: table file name -> rom / config name (for tables without a rom)
class TableMappings
{
public:
   bool Load(const std::filesystem::path& xmlPath, std::string& error);
   [[nodiscard]] std::string Find(const std::string& tableName) const;

private:
   std::vector<std::pair<std::string, std::string>> m_map; // table name (lower), rom
};

} // namespace teensyfx::dof
