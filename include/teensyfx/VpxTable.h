// SPDX-License-Identifier: GPL-3.0-or-later
// Reads what TeensyFX needs from a .vpx table file: the playfield size, every element's name, type and
// position, and the table script. A .vpx is a compound file (OLE structured storage); the elements are
// "GameStg/GameItem<N>" streams of VPX BIFF records.
#pragma once

#include "teensyfx/Color.h"

#include <filesystem>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace teensyfx {

// VPX ItemTypeEnum values
enum class VpxItemType : int
{
   Surface = 0, Flipper = 1, Timer = 2, Plunger = 3, Textbox = 4, Bumper = 5, Trigger = 6, Light = 7, Kicker = 8,
   Decal = 9, Gate = 10, Spinner = 11, Ramp = 12, Table = 13, LightCenter = 14, DragPoint = 15, Collection = 16,
   DispReel = 17, LightSeq = 18, Primitive = 19, Flasher = 20, Rubber = 21, HitTarget = 22, Ball = 23,
};

struct VpxItem
{
   int type = -1;
   std::string name;
   bool hasPos = false;      // playfield position known (not timers, backglass items...)
   float x = 0.f, y = 0.f;   // VPX units, y grows towards the player
   int timerInterval = -1;   // lights: the lamp number in tables using vpmMapLights
   bool hasColor = false;    // lights, flashers, bumpers: their light color
   Color color;
};

class VpxTable
{
public:
   // withPlayfieldImage: also reads the playfield image file data (playfieldImageData)
   bool Load(const std::filesystem::path& path, std::string& error, bool withPlayfieldImage = false);

   float left = 0.f, top = 0.f, right = 952.f, bottom = 2162.f; // playfield bounds
   std::string script;
   std::string playfieldImage;                // image name
   std::vector<uint8_t> playfieldImageData;   // its file (png, jpg, webp...) when asked for
   std::vector<VpxItem> items;

   // Case insensitive name lookup (VBScript names), nullptr if none
   [[nodiscard]] const VpxItem* Find(const std::string& name) const;
   // Playfield position normalized 0..1: x left to right, y back (0) to front (1)
   [[nodiscard]] bool Normalized(const VpxItem& item, float& nx, float& ny) const;

private:
   std::unordered_map<std::string, size_t> m_byName; // lower case name -> index
};

} // namespace teensyfx
