// SPDX-License-Identifier: GPL-3.0-or-later
// Automatic palettes: picks LED friendly colors from the table art (backglass image from the .directb2s
// beside the table, playfield image from the .vpx) and fills the standard palette slots.
#pragma once

#include "teensyfx/Palette.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace teensyfx {

// Accumulates the colors of one or more images, then picks the palette
class ArtColors
{
public:
   // Adds an encoded image (png, jpg, bmp, tga...). Each image counts with its weight whatever its size.
   // Returns false if it can't be decoded (webp is not supported).
   bool AddImage(const uint8_t* data, size_t size, float weight, std::string* error = nullptr);
   bool AddPixels(const uint8_t* rgba, int width, int height, float weight);

   // Fills primary, secondary, accent, dominant, background, highlight. Returns false (palette untouched)
   // when the art has too little color (black and white art, no image).
   bool Pick(Palette& out, std::string* summary = nullptr) const;
   [[nodiscard]] double Weight() const { return m_total; }

private:
   static constexpr int kBins = 36; // 10 degree hue bins
   struct Bin { double w = 0, r = 0, g = 0, b = 0; };
   Bin m_bins[kBins] {};
   double m_total = 0;   // sum of image weights
   double m_colorful = 0; // weighted share of colorful pixels
};

// The image of a .directb2s backglass file (the thumbnail when it is big enough, else the full image).
// Returns false if there is no such file or image.
bool ReadBackglassImage(const std::filesystem::path& b2sPath, std::vector<uint8_t>& imageData, std::string& error);

class VpxTable;

// Palette from a table's art: its backglass (.directb2s beside the table) and playfield image (table loaded with
// withPlayfieldImage). Returns false when the art gives no colors; summary says what was used and found.
bool TablePalette(const std::filesystem::path& tablePath, const VpxTable& table, Palette& out, std::string& summary);

// Makes a color LED friendly: full brightness, enough saturation
Color LedColor(const Color& c, float minSaturation = 0.55f);

} // namespace teensyfx
