// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - 5x7 pixel font (A-Z, 0-9, common punctuation; lower case shows as upper case).
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace teensyfx {

// The text as columns, left to right: bit r = row r (0 = top) of a 7 row font. Glyphs are proportional,
// `spacing` empty columns between them, a space is 3 columns wide. Unknown characters show as '?'.
std::vector<uint8_t> RenderPixelText(const std::string& text, int spacing = 1);

} // namespace teensyfx
