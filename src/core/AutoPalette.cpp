// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/AutoPalette.h"
#include "teensyfx/Util.h"

#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#endif

namespace teensyfx {
namespace {

#ifdef _WIN32
// Windows Imaging Component: the formats stb_image lacks (webp with the WebP image extension, tiff...),
// scaled down to at most 512 pixels while decoding
bool DecodeWithWic(const uint8_t* data, size_t size, std::vector<uint8_t>& rgba, int& width, int& height)
{
   const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
   const bool uninit = SUCCEEDED(init);
   bool ok = false;
   IWICImagingFactory* factory = nullptr;
   IWICStream* stream = nullptr;
   IWICBitmapDecoder* decoder = nullptr;
   IWICBitmapFrameDecode* frame = nullptr;
   IWICBitmapScaler* scaler = nullptr;
   IWICFormatConverter* converter = nullptr;
   do
   {
      if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
         break;
      if (FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size))))
         break;
      if (FAILED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || FAILED(decoder->GetFrame(0, &frame)))
         break;
      UINT w = 0, h = 0;
      if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0)
         break;
      const double k = std::min(1.0, 512.0 / std::max(w, h));
      const UINT sw = std::max(1u, static_cast<UINT>(w * k)), sh = std::max(1u, static_cast<UINT>(h * k));
      if (FAILED(factory->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(frame, sw, sh, WICBitmapInterpolationModeLinear)))
         break;
      if (FAILED(factory->CreateFormatConverter(&converter))
         || FAILED(converter->Initialize(scaler, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
         break;
      rgba.resize(static_cast<size_t>(sw) * sh * 4);
      if (FAILED(converter->CopyPixels(nullptr, sw * 4, static_cast<UINT>(rgba.size()), rgba.data())))
         break;
      width = static_cast<int>(sw);
      height = static_cast<int>(sh);
      ok = true;
   } while (false);
   if (converter) converter->Release();
   if (scaler) scaler->Release();
   if (frame) frame->Release();
   if (decoder) decoder->Release();
   if (stream) stream->Release();
   if (factory) factory->Release();
   if (uninit)
      CoUninitialize();
   return ok;
}
#endif

} // namespace
} // namespace teensyfx

namespace teensyfx {

Color LedColor(const Color& c, float minSaturation)
{
   float h, s, v;
   c.ToHSV(h, s, v);
   return Color::FromHSV(h, std::max(s, minSaturation), 1.f);
}

bool ArtColors::AddImage(const uint8_t* data, size_t size, float weight, std::string* error)
{
   int w = 0, h = 0, n = 0;
   uint8_t* px = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &n, 4);
   if (!px)
   {
#ifdef _WIN32
      std::vector<uint8_t> rgba;
      if (DecodeWithWic(data, size, rgba, w, h))
         return AddPixels(rgba.data(), w, h, weight);
#endif
      if (error)
      {
         const bool webp = size >= 12 && std::equal(data + 8, data + 12, "WEBP");
         char head[16];
         std::snprintf(head, sizeof(head), "%02x%02x%02x%02x", size > 0 ? data[0] : 0, size > 1 ? data[1] : 0, size > 2 ? data[2] : 0, size > 3 ? data[3] : 0);
         *error = webp ? "webp image not decoded (install the WebP Image Extension)" : std::string("unknown image format (starts ") + head + ")";
      }
      return false;
   }
   const bool ok = AddPixels(px, w, h, weight);
   stbi_image_free(px);
   return ok;
}

bool ArtColors::AddPixels(const uint8_t* rgba, int width, int height, float weight)
{
   if (width <= 0 || height <= 0 || weight <= 0.f)
      return false;
   // about 40000 samples per image
   const int step = std::max(1, static_cast<int>(std::sqrt(static_cast<double>(width) * height / 40000.0)));
   Bin bins[kBins] {};
   double samples = 0, colorful = 0, colorWeight = 0;
   for (int y = 0; y < height; y += step)
   {
      const uint8_t* row = rgba + static_cast<size_t>(y) * width * 4;
      for (int x = 0; x < width; x += step)
      {
         const uint8_t* p = row + static_cast<size_t>(x) * 4;
         samples++;
         if (p[3] < 128)
            continue;
         const Color c = Color::FromRGB8(p[0], p[1], p[2]);
         float h, s, v;
         c.ToHSV(h, s, v);
         // dark and grey parts of the art look like nothing on LEDs: vivid colors count most
         if (v < 0.3f || s < 0.4f)
            continue;
         colorful++;
         const double wgt = s * s * s * v; // skin tones, wood and warm light are everywhere in art: strong colors win
         Bin& b = bins[std::min(kBins - 1, static_cast<int>(h * kBins))];
         b.w += wgt;
         b.r += c.r * wgt;
         b.g += c.g * wgt;
         b.b += c.b * wgt;
         colorWeight += wgt;
      }
   }
   if (samples == 0)
      return false;
   m_total += weight;
   m_colorful += weight * colorful / samples;
   if (colorWeight > 0)
   {
      // each image counts with its weight, whatever its size
      const double k = weight / colorWeight;
      for (int i = 0; i < kBins; i++)
      {
         m_bins[i].w += bins[i].w * k;
         m_bins[i].r += bins[i].r * k;
         m_bins[i].g += bins[i].g * k;
         m_bins[i].b += bins[i].b * k;
      }
   }
   return true;
}

namespace {

float HueDistance(float a, float b)
{
   const float d = std::abs(a - b);
   return std::min(d, 1.f - d);
}

std::string Hex(const Color& c)
{
   char buf[8];
   std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", static_cast<int>(std::round(std::clamp(c.r, 0.f, 1.f) * 255)),
      static_cast<int>(std::round(std::clamp(c.g, 0.f, 1.f) * 255)), static_cast<int>(std::round(std::clamp(c.b, 0.f, 1.f) * 255)));
   return buf;
}

} // namespace

bool ArtColors::Pick(Palette& out, std::string* summary) const
{
   if (m_total <= 0 || m_colorful / m_total < 0.03)
   {
      if (summary)
         *summary = m_total <= 0 ? "no art" : "art has too little color";
      return false;
   }
   double sm[kBins];
   double total = 0;
   for (int i = 0; i < kBins; i++)
   {
      sm[i] = m_bins[i].w + 0.5 * (m_bins[(i + kBins - 1) % kBins].w + m_bins[(i + 1) % kBins].w);
      total += m_bins[i].w;
   }
   struct Peak { double w; float hue; Color color; };
   std::vector<Peak> peaks;
   for (int i = 0; i < kBins; i++)
   {
      const double l = sm[(i + kBins - 1) % kBins], r = sm[(i + 1) % kBins];
      if (sm[i] < l || sm[i] < r || (sm[i] == l && sm[i] == r) || sm[i] < total * 0.02)
         continue;
      double w = 0, cr = 0, cg = 0, cb = 0;
      for (int d = -1; d <= 1; d++)
      {
         const Bin& b = m_bins[(i + d + kBins) % kBins];
         w += b.w, cr += b.r, cg += b.g, cb += b.b;
      }
      if (w <= 0)
         continue;
      const Color c = LedColor(Color(static_cast<float>(cr / w), static_cast<float>(cg / w), static_cast<float>(cb / w)));
      float h, s, v;
      c.ToHSV(h, s, v);
      peaks.push_back({ sm[i], h, c });
   }
   if (peaks.empty())
   {
      if (summary)
         *summary = "no clear colors in the art";
      return false;
   }
   std::sort(peaks.begin(), peaks.end(), [](const Peak& a, const Peak& b) { return a.w > b.w; });
   const Peak& primary = peaks[0];
   const Peak* secondary = nullptr;
   const Peak* accent = nullptr;
   for (const Peak& p : peaks)
   {
      if (!secondary && HueDistance(p.hue, primary.hue) >= 0.125f)
         secondary = &p;
      else if (secondary && !accent && HueDistance(p.hue, primary.hue) >= 0.125f && HueDistance(p.hue, secondary->hue) >= 0.125f)
         accent = &p;
   }
   const Color c1 = primary.color;
   float h1, s1, v1;
   c1.ToHSV(h1, s1, v1);
   // single color art: a neighbour hue as secondary
   const Color c2 = secondary ? secondary->color : Color::FromHSV(h1 + 0.083f, s1, 1.f);
   const Color c3 = accent ? accent->color : Lerp(c2, Color::White(), 0.35f);
   out.Set("primary", c1);
   out.Set("dominant", c1);
   out.Set("secondary", c2);
   out.Set("accent", c3);
   out.Set("highlight", Lerp(c1, Color::White(), 0.55f));
   out.Set("background", c1 * 0.12f);
   if (summary)
   {
      std::string s = "primary " + Hex(c1) + ", secondary " + Hex(c2) + (secondary ? "" : " (derived)") + ", accent " + Hex(c3) + (accent ? "" : " (derived)");
      s += " - " + std::to_string(peaks.size()) + " color" + (peaks.size() == 1 ? "" : "s") + " found, "
         + std::to_string(static_cast<int>(std::round(100.0 * m_colorful / m_total))) + "% of the art is colorful";
      *summary = s;
   }
   return true;
}

namespace {

// Base64 attribute text, XML entities (&#xD;&#xA; line breaks) and white space skipped
std::vector<uint8_t> DecodeBase64(const std::string& s, size_t from, size_t to)
{
   static int8_t map[256];
   static bool init = false;
   if (!init)
   {
      std::fill(std::begin(map), std::end(map), static_cast<int8_t>(-1));
      const char* a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
      for (int i = 0; i < 64; i++)
         map[static_cast<uint8_t>(a[i])] = static_cast<int8_t>(i);
      init = true;
   }
   std::vector<uint8_t> out;
   out.reserve((to - from) * 3 / 4);
   uint32_t acc = 0;
   int bits = 0;
   for (size_t i = from; i < to; i++)
   {
      const char c = s[i];
      if (c == '&')
      {
         while (i < to && s[i] != ';')
            i++;
         continue;
      }
      if (c == '=')
         break;
      const int v = map[static_cast<uint8_t>(c)];
      if (v < 0)
         continue;
      acc = acc << 6 | static_cast<uint32_t>(v);
      bits += 6;
      if (bits >= 8)
      {
         bits -= 8;
         out.push_back(static_cast<uint8_t>(acc >> bits & 0xFF));
      }
   }
   return out;
}

bool ImageAttribute(const std::string& xml, const char* element, std::vector<uint8_t>& data)
{
   const size_t e = xml.find(std::string("<") + element);
   if (e == std::string::npos)
      return false;
   const size_t v = xml.find("Value=\"", e);
   const size_t close = xml.find('>', e);
   if (v == std::string::npos || (close != std::string::npos && close < v))
      return false;
   const size_t start = v + 7, end = xml.find('"', start);
   if (end == std::string::npos || end - start < 100)
      return false;
   data = DecodeBase64(xml, start, end);
   return !data.empty();
}

} // namespace

bool ReadBackglassImage(const std::filesystem::path& b2sPath, std::vector<uint8_t>& imageData, std::string& error)
{
   std::ifstream f(b2sPath, std::ios::binary);
   if (!f)
   {
      error = "no backglass file";
      return false;
   }
   const std::string xml((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
   // the thumbnail is enough for colors when it is not tiny, and much faster to decode
   std::vector<uint8_t> thumb;
   if (ImageAttribute(xml, "ThumbnailImage", thumb))
   {
      int w = 0, h = 0, n = 0;
      if (stbi_info_from_memory(thumb.data(), static_cast<int>(thumb.size()), &w, &h, &n) && w >= 150)
      {
         imageData = std::move(thumb);
         return true;
      }
   }
   if (ImageAttribute(xml, "BackglassImage", imageData))
      return true;
   error = "no backglass image in " + PathToUtf8(b2sPath.filename());
   return false;
}

} // namespace teensyfx

#include "teensyfx/VpxTable.h"

namespace teensyfx {

bool TablePalette(const std::filesystem::path& tablePath, const VpxTable& table, Palette& out, std::string& summary)
{
   ArtColors art;
   std::vector<std::string> used, problems;
   std::vector<uint8_t> b2s;
   std::string error;
   // "<table>.directb2s", else "<folder>.directb2s" (folder per table layout), else the folder's only backglass
   std::filesystem::path b2sPath = tablePath;
   b2sPath.replace_extension(".directb2s");
   std::error_code ec;
   if (!std::filesystem::exists(b2sPath, ec))
   {
      const std::filesystem::path folder = tablePath.parent_path();
      const std::filesystem::path named = folder / (folder.filename().native() + std::filesystem::path(".directb2s").native());
      if (std::filesystem::exists(named, ec))
         b2sPath = named;
      else
      {
         std::vector<std::filesystem::path> found;
         for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
            if (entry.is_regular_file(ec) && IEquals(PathToUtf8(entry.path().extension()), ".directb2s"))
               found.push_back(entry.path());
         if (found.size() == 1)
            b2sPath = found.front();
      }
   }
   if (ReadBackglassImage(b2sPath, b2s, error))
   {
      if (art.AddImage(b2s.data(), b2s.size(), 1.f, &error))
         used.push_back("backglass");
      else
         problems.push_back("backglass: " + error);
   }
   if (!table.playfieldImageData.empty())
   {
      if (art.AddImage(table.playfieldImageData.data(), table.playfieldImageData.size(), 0.6f, &error))
         used.push_back("playfield");
      else
         problems.push_back("playfield image: " + error);
   }
   std::string picked;
   const bool ok = art.Pick(out, &picked);
   summary = used.empty() ? "no art" : "from the " + used[0] + (used.size() > 1 ? " and " + used[1] : "") + ": " + picked;
   for (const std::string& p : problems)
      summary += "; " + p;
   return ok;
}

} // namespace teensyfx
