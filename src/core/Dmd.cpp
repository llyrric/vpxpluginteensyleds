// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Dmd.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace teensyfx {

namespace {

float Alpha(double dt, double tau)
{
   if (dt <= 0.0)
      return 0.f;
   return static_cast<float>(1.0 - std::exp(-dt / tau));
}

Color FullBright(const Color& c)
{
   const float m = c.Max();
   return m > 1e-4f ? c * (1.f / m) : Color::White();
}

Color MixColor(const Color& a, const Color& b, float t)
{
   return a + (b - a) * t;
}

const char* FormatName(DmdFormat f)
{
   switch (f)
   {
   case DmdFormat::Lum32F: return "luminance";
   case DmdFormat::Srgb888: return "RGB888";
   case DmdFormat::Srgb565: return "RGB565";
   }
   return "?";
}

int HueDistance(int a, int b, int n)
{
   const int d = std::abs(a - b) % n;
   return std::min(d, n - d);
}

} // namespace

void DmdAnalyzer::Reset()
{
   m_lastSource = 0;
   m_lastFrameId = 0;
   m_haveFrame = false;
   m_lastFeed = -1.0;
   m_lastFrameTime = -1.0;
   m_lastTick = -1.0;
   m_ref.fill(0.f);
   m_avgDiff = 0.f;
   m_slowLum = 0.f;
   m_sceneArmed = m_flashArmed = true;
   m_lastScene = m_lastFlash = -10.0;
   m_pending.clear();
   m_bins.fill({});
   m_hueGroupsSeen = 0;
   m_colorizer = false;
   m_colorFormat = false;
   m_colorsValid = false;
   m_accentTarget = m_highlightTarget = m_accentOut = m_highlightOut = Color::White();
   m_weight = 0.f;
   m_stats = {};
}

void DmdAnalyzer::Feed(const DmdFrameView& f, double now)
{
   if (f.data == nullptr || f.width == 0 || f.height == 0)
      return;
   const bool newSource = !m_haveFrame || f.sourceId != m_lastSource;
   m_lastFeed = now; // the source is there, even while its picture does not change
   if (!newSource && f.frameId == m_lastFrameId)
      return;
   const double dt = newSource ? 0.0 : std::min(now - m_lastFrameTime, 1.0);
   m_lastSource = f.sourceId;
   m_lastFrameId = f.frameId;
   m_lastFrameTime = now;
   m_haveFrame = true;
   if (newSource)
   {
      m_colorizer = f.colorizer;
      m_colorFormat = f.format != DmdFormat::Lum32F;
      m_hueGroupsSeen = 0;
      m_stats.width = f.width;
      m_stats.height = f.height;
      m_stats.format = std::string(FormatName(f.format)) + (f.colorizer ? ", colorization" : "");
   }
   m_stats.frames++;

   // Sample at most ~16k dots (large LCD sources are subsampled)
   const unsigned int w = f.width, h = f.height;
   const unsigned int stride = std::max(1u, static_cast<unsigned int>(std::ceil(std::sqrt(static_cast<double>(w) * h / 16384.0))));
   std::array<float, kGridW * kGridH> grid {};
   std::array<int, kGridW * kGridH> counts {};
   std::array<HueBin, kHues> bins {};
   double lumSum = 0.0;
   int samples = 0;
   const auto* lum = static_cast<const float*>(f.data);
   const auto* rgb = static_cast<const uint8_t*>(f.data);
   const auto* rgb565 = static_cast<const uint16_t*>(f.data);
   for (unsigned int y = 0; y < h; y += stride)
   {
      const int gy = static_cast<int>(y * kGridH / h);
      for (unsigned int x = 0; x < w; x += stride)
      {
         const size_t i = static_cast<size_t>(y) * w + x;
         Color c;
         switch (f.format)
         {
         case DmdFormat::Lum32F:
         {
            const float l = std::clamp(lum[i], 0.f, 1.f);
            c = { l, l, l };
            break;
         }
         case DmdFormat::Srgb888:
            c = Color::FromRGB8(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
            break;
         case DmdFormat::Srgb565:
         {
            const uint16_t p = rgb565[i];
            c = { ((p >> 11) & 31) / 31.f, ((p >> 5) & 63) / 63.f, (p & 31) / 31.f };
            break;
         }
         }
         const float l = c.Luma();
         const int g = gy * kGridW + static_cast<int>(x * kGridW / w);
         grid[static_cast<size_t>(g)] += l;
         counts[static_cast<size_t>(g)]++;
         lumSum += l;
         samples++;
         if (m_colorFormat)
         {
            float hue, sat, val;
            c.ToHSV(hue, sat, val);
            if (val > 0.12f && sat > 0.3f)
            {
               const int b = std::clamp(static_cast<int>(hue * kHues), 0, kHues - 1);
               const float wgt = sat * val;
               HueBin& bin = bins[static_cast<size_t>(b)];
               bin.weight += wgt;
               bin.r += c.r * wgt;
               bin.g += c.g * wgt;
               bin.b += c.b * wgt;
            }
         }
      }
   }
   if (samples == 0)
      return;
   for (size_t i = 0; i < grid.size(); i++)
      if (counts[i] > 0)
         grid[i] /= static_cast<float>(counts[i]);
   const float mean = static_cast<float>(lumSum / samples);

   if (newSource)
   {
      m_ref = grid;
      m_slowLum = mean;
      m_avgDiff = 0.f;
      m_sceneArmed = m_flashArmed = true;
   }
   else
   {
      // Reactions: compare with the recent picture
      float diff = 0.f;
      for (size_t i = 0; i < grid.size(); i++)
         diff += std::abs(grid[i] - m_ref[i]);
      diff /= static_cast<float>(grid.size());
      const float jump = mean - m_slowLum;

      bool flashed = false;
      if (jump < flashThreshold * 0.5f)
         m_flashArmed = true;
      if (m_flashArmed && jump > flashThreshold && mean > 0.25f && now - m_lastFlash >= flashCooldown)
      {
         m_flashArmed = false;
         m_lastFlash = now;
         flashed = true;
         m_stats.flashes++;
         m_pending.emplace_back(kDmdFlashEvent, static_cast<int>(std::clamp(jump / 0.5f, 0.4f, 1.f) * 255.f));
      }
      const float sceneLevel = std::max(sceneThreshold, sceneContrast * m_avgDiff);
      if (diff < sceneLevel * 0.6f)
         m_sceneArmed = true;
      if (m_sceneArmed && diff > sceneLevel && now - m_lastScene >= sceneCooldown)
      {
         m_sceneArmed = false;
         m_lastScene = now;
         if (!flashed) // a flash is already the reaction to this change
         {
            m_stats.scenes++;
            m_pending.emplace_back(kDmdSceneEvent, static_cast<int>(std::clamp(diff / 0.25f, 0.35f, 1.f) * 255.f));
         }
      }

      const float aRef = Alpha(dt, 0.15);
      for (size_t i = 0; i < grid.size(); i++)
         m_ref[i] += (grid[i] - m_ref[i]) * aRef;
      m_slowLum += (mean - m_slowLum) * Alpha(dt, 0.5);
      m_avgDiff += (diff - m_avgDiff) * Alpha(dt, 3.0);
   }

   if (m_colorFormat)
   {
      for (HueBin& b : bins)
      {
         b.weight /= static_cast<float>(samples);
         b.r /= static_cast<float>(samples);
         b.g /= static_cast<float>(samples);
         b.b /= static_cast<float>(samples);
      }
      // coarse hue groups present in this frame (a single tinted monochrome DMD only ever shows one or two)
      for (int g = 0; g < 8; g++)
      {
         float cover = 0.f;
         for (int k = 0; k < 3; k++)
            cover += bins[static_cast<size_t>(g * 3 + k)].weight;
         if (cover > 0.03f)
            m_hueGroupsSeen |= 1u << g;
      }
      UpdateColors(bins, newSource ? 1.f : Alpha(dt, 0.6));
   }
}

void DmdAnalyzer::UpdateColors(const std::array<HueBin, kHues>& frameBins, float alpha)
{
   for (size_t i = 0; i < m_bins.size(); i++)
   {
      HueBin& s = m_bins[i];
      const HueBin& f = frameBins[i];
      s.weight += (f.weight - s.weight) * alpha;
      s.r += (f.r - s.r) * alpha;
      s.g += (f.g - s.g) * alpha;
      s.b += (f.b - s.b) * alpha;
   }
   // Score each hue with its neighbours, so a hue on a bin border is not split in two
   std::array<float, kHues> score {};
   for (int i = 0; i < kHues; i++)
      score[static_cast<size_t>(i)] = m_bins[static_cast<size_t>(i)].weight
         + 0.5f * (m_bins[static_cast<size_t>((i + kHues - 1) % kHues)].weight + m_bins[static_cast<size_t>((i + 1) % kHues)].weight);
   auto colorAt = [&](int i) {
      Color sum;
      float wsum = 0.f;
      for (int k = -1; k <= 1; k++)
      {
         const HueBin& b = m_bins[static_cast<size_t>((i + k + kHues) % kHues)];
         sum += Color(b.r, b.g, b.b);
         wsum += b.weight;
      }
      return FullBright(wsum > 0.f ? sum * (1.f / wsum) : Color::White());
   };
   int best = 0;
   for (int i = 1; i < kHues; i++)
      if (score[static_cast<size_t>(i)] > score[static_cast<size_t>(best)])
         best = i;
   m_colorsValid = score[static_cast<size_t>(best)] >= 0.01f;
   if (!m_colorsValid)
      return;
   int second = -1;
   for (int i = 0; i < kHues; i++)
      if (HueDistance(i, best, kHues) >= 3 && score[static_cast<size_t>(i)] >= 0.2f * score[static_cast<size_t>(best)]
         && (second < 0 || score[static_cast<size_t>(i)] > score[static_cast<size_t>(second)]))
         second = i;
   m_accentTarget = colorAt(best);
   if (second >= 0)
      m_highlightTarget = colorAt(second);
   else
   {
      // one hue only: a neighbouring hue, so the two colors still differ without washing out to white
      float h, s, v;
      m_accentTarget.ToHSV(h, s, v);
      m_highlightTarget = Color::FromHSV(h + 0.08f, std::max(0.6f, s * 0.9f), 1.f);
   }
}

void DmdAnalyzer::Tick(double now, std::vector<std::pair<EventKey, int>>& events)
{
   const double dt = m_lastTick < 0.0 ? 0.0 : std::min(now - m_lastTick, 1.0);
   m_lastTick = now;
   for (const auto& [key, value] : m_pending)
   {
      events.emplace_back(key, std::max(1, value));
      events.emplace_back(key, 0);
   }
   m_pending.clear();

   const bool colorized = m_colorFormat && (m_colorizer || std::popcount(m_hueGroupsSeen) >= 3);
   if (colorized)
      m_stats.colorized = true;
   const bool present = m_lastFeed >= 0.0 && now - m_lastFeed < 2.0;
   const float target = colorized && m_colorsValid && present ? 1.f : 0.f;
   if (m_weight < 0.01f && target > 0.f)
   {
      // fading in: start from the current colors
      m_accentOut = m_accentTarget;
      m_highlightOut = m_highlightTarget;
   }
   m_weight += (target - m_weight) * Alpha(dt, 1.0);
   if (m_weight < 0.001f)
      m_weight = 0.f;
   if (m_colorsValid)
   {
      const float a = Alpha(dt, 0.35);
      m_accentOut = FullBright(MixColor(m_accentOut, m_accentTarget, a)); // full bright: no dim colors halfway
      m_highlightOut = FullBright(MixColor(m_highlightOut, m_highlightTarget, a));
   }
}

} // namespace teensyfx
