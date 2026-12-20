// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Layout.h"

#include <cmath>

namespace teensyfx {

void ZoneMapper::Build(const CabinetLayout& layout)
{
   m_outputLengths = layout.outputLengths;
   const auto& pixels = layout.Pixels();
   m_targets.resize(pixels.size());
   for (size_t i = 0; i < pixels.size(); i++)
   {
      const PixelInfo& p = pixels[i];
      const Zone& z = layout.zones[p.zone];
      Color trim(z.brightness, z.brightness, z.brightness);
      for (const LedCorrection& c : layout.corrections)
         if (c.output == p.output && p.offset >= c.first && p.offset <= c.last)
            trim = trim * c.rgb * c.gain;
      m_targets[i] = { p.output, p.offset * 3, z.colorOrder, trim };
   }
   m_brightness = -1.f; // force LUT rebuild
}

void ZoneMapper::SetOutputCurve(float brightness, float gamma)
{
   brightness = std::clamp(brightness, 0.f, 1.f);
   gamma = std::clamp(gamma, 0.5f, 4.f);
   if (brightness == m_brightness && gamma == m_gamma)
      return;
   m_brightness = brightness;
   m_gamma = gamma;
   for (size_t i = 0; i < m_lut.size(); i++)
   {
      const float in = static_cast<float>(i) / static_cast<float>(m_lut.size() - 1);
      m_lut[i] = static_cast<uint8_t>(std::lround(255.f * brightness * std::pow(in, gamma)));
   }
}

void ZoneMapper::Map(const std::vector<Color>& canvas, std::array<std::vector<uint8_t>, 8>& out) const
{
   for (size_t o = 0; o < 8; o++)
      out[o].assign(static_cast<size_t>(std::max(0, m_outputLengths[o])) * 3, 0);
   const size_t n = std::min(canvas.size(), m_targets.size());
   const float lutMax = static_cast<float>(m_lut.size() - 1);
   for (size_t i = 0; i < n; i++)
   {
      const Target& t = m_targets[i];
      const Color c = canvas[i] * t.trim;
      const uint8_t r = m_lut[static_cast<size_t>(std::clamp(c.r, 0.f, 1.f) * lutMax + 0.5f)];
      const uint8_t g = m_lut[static_cast<size_t>(std::clamp(c.g, 0.f, 1.f) * lutMax + 0.5f)];
      const uint8_t b = m_lut[static_cast<size_t>(std::clamp(c.b, 0.f, 1.f) * lutMax + 0.5f)];
      uint8_t* d = out[static_cast<size_t>(t.output)].data() + t.byteOffset;
      switch (t.order)
      {
      case ColorOrder::RGB: d[0] = r; d[1] = g; d[2] = b; break;
      case ColorOrder::RBG: d[0] = r; d[1] = b; d[2] = g; break;
      case ColorOrder::GRB: d[0] = g; d[1] = r; d[2] = b; break;
      case ColorOrder::GBR: d[0] = g; d[1] = b; d[2] = r; break;
      case ColorOrder::BRG: d[0] = b; d[1] = r; d[2] = g; break;
      case ColorOrder::BGR: d[0] = b; d[1] = g; d[2] = r; break;
      }
   }
}

} // namespace teensyfx
