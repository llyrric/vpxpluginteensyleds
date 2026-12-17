// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/VpxTable.h"
#include "teensyfx/Util.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>

namespace teensyfx {

namespace {

// ------------------------------------------------------------------------------------------------
// Compound file (MS-CFB) reader: reads streams sector by sector, so large tables are not loaded whole

class CompoundFile
{
public:
   struct Entry
   {
      std::string name;
      int type = 0; // 1 storage, 2 stream, 5 root
      uint32_t left = kNone, right = kNone, child = kNone;
      uint32_t start = 0;
      uint64_t size = 0;
   };

   bool Open(const std::filesystem::path& path, std::string& error)
   {
      m_file.open(path, std::ios::binary);
      if (!m_file)
         return Fail(error, "cannot open the file");
      uint8_t h[512];
      if (!Read(0, h, sizeof(h)))
         return Fail(error, "file too short");
      static const uint8_t sig[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
      if (std::memcmp(h, sig, 8) != 0)
         return Fail(error, "not a VPX file (no compound file header)");
      m_sectorShift = U16(h + 0x1E);
      m_miniShift = U16(h + 0x20);
      if (m_sectorShift < 7 || m_sectorShift > 16 || m_miniShift > m_sectorShift)
         return Fail(error, "bad compound file header");
      m_sectorSize = 1u << m_sectorShift;
      const uint32_t fatSectors = U32(h + 0x2C);
      const uint32_t firstDir = U32(h + 0x30);
      m_miniCutoff = U32(h + 0x38);
      const uint32_t firstMiniFat = U32(h + 0x3C);
      uint32_t difatSector = U32(h + 0x44);
      const uint32_t difatCount = U32(h + 0x48);

      // FAT sector list: 109 entries in the header, then DIFAT sectors
      std::vector<uint32_t> fatList;
      for (int i = 0; i < 109 && fatList.size() < fatSectors; i++)
         fatList.push_back(U32(h + 0x4C + i * 4));
      std::vector<uint8_t> buf(m_sectorSize);
      for (uint32_t d = 0; d < difatCount && difatSector < kMaxReg && fatList.size() < fatSectors; d++)
      {
         if (!ReadSector(difatSector, buf.data()))
            return Fail(error, "bad DIFAT");
         const uint32_t per = m_sectorSize / 4 - 1;
         for (uint32_t i = 0; i < per && fatList.size() < fatSectors; i++)
            fatList.push_back(U32(buf.data() + i * 4));
         difatSector = U32(buf.data() + per * 4);
      }
      m_fat.reserve(static_cast<size_t>(fatSectors) * (m_sectorSize / 4));
      for (uint32_t s : fatList)
      {
         if (!ReadSector(s, buf.data()))
            return Fail(error, "bad FAT");
         for (uint32_t i = 0; i < m_sectorSize / 4; i++)
            m_fat.push_back(U32(buf.data() + i * 4));
      }
      // Directory
      std::vector<uint8_t> dir;
      if (!ReadChain(firstDir, UINT64_MAX, dir))
         return Fail(error, "bad directory");
      for (size_t off = 0; off + 128 <= dir.size(); off += 128)
      {
         const uint8_t* e = dir.data() + off;
         Entry en;
         const int nameBytes = std::min<int>(U16(e + 0x40), 64);
         for (int i = 0; i + 1 < nameBytes - 1; i += 2)
         {
            const uint16_t c = U16(e + i);
            en.name += c < 128 ? static_cast<char>(c) : '?';
         }
         en.type = e[0x42];
         en.left = U32(e + 0x44);
         en.right = U32(e + 0x48);
         en.child = U32(e + 0x4C);
         en.start = U32(e + 0x74);
         en.size = m_sectorShift == 9 ? U32(e + 0x78) : (static_cast<uint64_t>(U32(e + 0x7C)) << 32 | U32(e + 0x78));
         m_entries.push_back(std::move(en));
      }
      if (m_entries.empty() || m_entries[0].type != 5)
         return Fail(error, "no root entry");
      // Mini FAT and the mini stream (stored in the root entry's chain)
      std::vector<uint8_t> miniFat;
      if (firstMiniFat < kMaxReg && !ReadChain(firstMiniFat, UINT64_MAX, miniFat))
         return Fail(error, "bad mini FAT");
      for (size_t i = 0; i + 4 <= miniFat.size(); i += 4)
         m_miniFat.push_back(U32(miniFat.data() + i));
      for (uint32_t s = m_entries[0].start; s < kMaxReg && m_rootChain.size() <= m_fat.size(); s = Next(s))
         m_rootChain.push_back(s);
      return true;
   }

   [[nodiscard]] const std::vector<Entry>& Entries() const { return m_entries; }

   // Children of a storage entry
   [[nodiscard]] std::vector<uint32_t> Children(uint32_t storage) const
   {
      std::vector<uint32_t> out, stack;
      if (storage >= m_entries.size())
         return out;
      if (m_entries[storage].child < m_entries.size())
         stack.push_back(m_entries[storage].child);
      while (!stack.empty() && out.size() < m_entries.size())
      {
         const uint32_t i = stack.back();
         stack.pop_back();
         out.push_back(i);
         if (m_entries[i].left < m_entries.size())
            stack.push_back(m_entries[i].left);
         if (m_entries[i].right < m_entries.size())
            stack.push_back(m_entries[i].right);
      }
      return out;
   }

   bool ReadStream(uint32_t entry, std::vector<uint8_t>& out, uint64_t limit = UINT64_MAX)
   {
      const Entry& e = m_entries[entry];
      out.clear();
      if (e.size == 0)
         return true;
      if (e.size >= m_miniCutoff)
      {
         const uint64_t want = std::min(e.size, limit);
         if (want < e.size)
         {
            ReadChain(e.start, ((want + m_sectorSize - 1) / m_sectorSize) * m_sectorSize, out);
            if (out.size() > want)
               out.resize(static_cast<size_t>(want));
            return !out.empty();
         }
         return ReadChain(e.start, e.size, out);
      }
      // mini stream
      const uint32_t miniSize = 1u << m_miniShift;
      out.reserve(static_cast<size_t>(e.size));
      uint32_t s = e.start;
      std::vector<uint8_t> buf(miniSize);
      while (out.size() < e.size && s < m_miniFat.size())
      {
         const uint64_t pos = static_cast<uint64_t>(s) << m_miniShift; // offset in the mini stream
         const uint64_t sectorIdx = pos >> m_sectorShift;
         if (sectorIdx >= m_rootChain.size())
            return false;
         const uint64_t fileOff = (static_cast<uint64_t>(m_rootChain[sectorIdx]) + 1) * m_sectorSize + (pos & (m_sectorSize - 1));
         if (!Read(fileOff, buf.data(), miniSize))
            return false;
         const size_t take = static_cast<size_t>(std::min<uint64_t>(miniSize, e.size - out.size()));
         out.insert(out.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(take));
         s = m_miniFat[s];
      }
      return out.size() == e.size;
   }

private:
   static constexpr uint32_t kNone = 0xFFFFFFFFu;
   static constexpr uint32_t kMaxReg = 0xFFFFFFFAu;
   static uint16_t U16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
   static uint32_t U32(const uint8_t* p) { return static_cast<uint32_t>(p[0] | p[1] << 8 | p[2] << 16) | static_cast<uint32_t>(p[3]) << 24; }
   static bool Fail(std::string& error, const char* msg)
   {
      error = msg;
      return false;
   }
   uint32_t Next(uint32_t s) const { return s < m_fat.size() ? m_fat[s] : kNone; }
   bool Read(uint64_t off, uint8_t* dst, size_t n)
   {
      m_file.clear();
      m_file.seekg(static_cast<std::streamoff>(off));
      m_file.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(n));
      return static_cast<size_t>(m_file.gcount()) == n;
   }
   bool ReadSector(uint32_t s, uint8_t* dst) { return Read((static_cast<uint64_t>(s) + 1) * m_sectorSize, dst, m_sectorSize); }
   bool ReadChain(uint32_t s, uint64_t size, std::vector<uint8_t>& out)
   {
      std::vector<uint8_t> buf(m_sectorSize);
      size_t guard = 0;
      while (s < kMaxReg && out.size() < size)
      {
         if (++guard > m_fat.size() + 1 || !ReadSector(s, buf.data()))
            return false;
         const size_t take = static_cast<size_t>(std::min<uint64_t>(m_sectorSize, size - out.size()));
         out.insert(out.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(take));
         s = Next(s);
      }
      return size == UINT64_MAX || out.size() == size;
   }

   std::ifstream m_file;
   uint32_t m_sectorShift = 9, m_miniShift = 6, m_sectorSize = 512, m_miniCutoff = 4096;
   std::vector<uint32_t> m_fat, m_miniFat, m_rootChain;
   std::vector<Entry> m_entries;
};

// ------------------------------------------------------------------------------------------------
// VPX BIFF records: [int32 size (tag included)][4 char tag][data]

struct Record
{
   std::string tag;
   const uint8_t* data = nullptr;
   size_t size = 0;
};

int32_t I32(const uint8_t* p) { int32_t v; std::memcpy(&v, p, 4); return v; }
float F32(const uint8_t* p) { float v; std::memcpy(&v, p, 4); return v; }

// Calls fn for each record; 'CODE' records (the script) carry their text after the record
template <class Fn> void ForEachRecord(const std::vector<uint8_t>& s, size_t start, Fn&& fn)
{
   size_t pos = start;
   while (pos + 8 <= s.size())
   {
      const int32_t len = I32(s.data() + pos);
      if (len < 4)
         break;
      Record r;
      r.tag.assign(reinterpret_cast<const char*>(s.data() + pos + 4), 4);
      r.data = s.data() + pos + 8;
      r.size = static_cast<size_t>(len) - 4;
      pos += 4 + static_cast<size_t>(len);
      if (r.tag == "CODE" && pos + 4 <= s.size())
      {
         // script: int32 length + text, after the (empty) record
         const int32_t n = I32(s.data() + pos);
         if (n >= 0 && pos + 4 + static_cast<size_t>(n) <= s.size())
         {
            r.data = s.data() + pos + 4;
            r.size = static_cast<size_t>(n);
            pos += 4 + static_cast<size_t>(n);
         }
      }
      if (pos > s.size())
         break;
      if (!fn(r))
         break;
   }
}

std::string WideName(const Record& r)
{
   // int32 count, then UTF-16 characters (count is in characters or in bytes depending on the version)
   if (r.size < 4)
      return {};
   const int32_t n = I32(r.data);
   const size_t avail = (r.size - 4) / 2;
   size_t chars = n >= 0 && static_cast<size_t>(n) <= avail ? static_cast<size_t>(n) : avail;
   if (n >= 0 && static_cast<size_t>(n) == r.size - 4)
      chars = static_cast<size_t>(n) / 2; // count in bytes
   std::string out;
   for (size_t i = 0; i < chars; i++)
   {
      const uint16_t c = static_cast<uint16_t>(r.data[4 + i * 2] | r.data[5 + i * 2] << 8);
      if (c == 0)
         break;
      out += c < 128 ? static_cast<char>(c) : '_';
   }
   return out;
}

// int32 length + 8 bit characters
std::string NarrowString(const Record& r)
{
   if (r.size < 4)
      return {};
   const int32_t n = I32(r.data);
   const size_t len = n < 0 ? 0 : std::min(static_cast<size_t>(n), r.size - 4);
   return std::string(reinterpret_cast<const char*>(r.data + 4), len);
}

} // namespace

bool VpxTable::Load(const std::filesystem::path& path, std::string& error, bool withPlayfieldImage)
{
   *this = VpxTable();
   CompoundFile cf;
   if (!cf.Open(path, error))
   {
      error = PathToUtf8(path) + ": " + error;
      return false;
   }
   const auto& entries = cf.Entries();
   uint32_t gameStg = UINT32_MAX;
   for (uint32_t c : cf.Children(0))
      if (entries[c].type == 1 && IEquals(entries[c].name, "GameStg"))
         gameStg = c;
   if (gameStg == UINT32_MAX)
   {
      error = PathToUtf8(path) + ": no GameStg storage";
      return false;
   }
   std::map<int, uint32_t> itemStreams;
   std::vector<uint32_t> imageStreams;
   uint32_t gameData = UINT32_MAX;
   for (uint32_t c : cf.Children(gameStg))
   {
      const std::string& n = entries[c].name;
      if (entries[c].type != 2)
         continue;
      if (n == "GameData")
         gameData = c;
      else if (n.rfind("GameItem", 0) == 0)
         itemStreams[std::atoi(n.c_str() + 8)] = c;
      else if (n.rfind("Image", 0) == 0)
         imageStreams.push_back(c);
   }
   std::vector<uint8_t> buf;
   if (gameData != UINT32_MAX && cf.ReadStream(gameData, buf))
   {
      ForEachRecord(buf, 0, [&](const Record& r) {
         if (r.size >= 4)
         {
            if (r.tag == "LEFT") left = F32(r.data);
            else if (r.tag == "TOPX") top = F32(r.data);
            else if (r.tag == "RGHT") right = F32(r.data);
            else if (r.tag == "BOTM") bottom = F32(r.data);
         }
         if (r.tag == "IMAG")
            playfieldImage = NarrowString(r);
         if (r.tag == "CODE")
            script.assign(reinterpret_cast<const char*>(r.data), r.size);
         return true;
      });
   }
   if (right - left < 1.f || bottom - top < 1.f)
   {
      left = 0.f, top = 0.f, right = 952.f, bottom = 2162.f;
   }

   for (const auto& [index, entry] : itemStreams)
   {
      if (!cf.ReadStream(entry, buf) || buf.size() < 4)
         continue;
      VpxItem item;
      item.type = I32(buf.data());
      bool inDragPoint = false, haveCenter = false, havePos = false;
      float cx = 0, cy = 0, px = 0, py = 0, fx = 0, fy = 0, sx = 0, sy = 0;
      bool haveFlasherX = false, haveFlasherY = false;
      int dragPoints = 0;
      ForEachRecord(buf, 4, [&](const Record& r) {
         if (r.tag == "DPNT")
            inDragPoint = true;
         else if (r.tag == "ENDB")
         {
            if (!inDragPoint)
               return false; // end of the item
            inDragPoint = false;
         }
         else if (r.tag == "VCEN" && r.size >= 8)
         {
            if (inDragPoint)
            {
               sx += F32(r.data);
               sy += F32(r.data + 4);
               dragPoints++;
            }
            else if (!haveCenter)
            {
               cx = F32(r.data);
               cy = F32(r.data + 4);
               haveCenter = true;
            }
         }
         else if (r.tag == "VPOS" && r.size >= 8 && !inDragPoint)
         {
            px = F32(r.data);
            py = F32(r.data + 4);
            havePos = true;
         }
         else if (r.tag == "FLAX" && r.size >= 4) { fx = F32(r.data); haveFlasherX = true; }
         else if (r.tag == "FLAY" && r.size >= 4) { fy = F32(r.data); haveFlasherY = true; }
         else if (r.tag == "NAME" && !inDragPoint)
            item.name = WideName(r);
         else if (r.tag == "TMIN" && r.size >= 4 && !inDragPoint)
            item.timerInterval = I32(r.data);
         else if (r.tag == "COLR" && r.size >= 4 && !inDragPoint)
         {
            const uint32_t c = static_cast<uint32_t>(I32(r.data)); // 0x00BBGGRR
            item.color = Color::FromRGB8(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF);
            item.hasColor = true;
         }
         return true;
      });
      switch (static_cast<VpxItemType>(item.type))
      {
      case VpxItemType::Timer:
      case VpxItemType::Textbox:
      case VpxItemType::DispReel:
      case VpxItemType::LightSeq:
      case VpxItemType::Collection:
         break; // no playfield position
      case VpxItemType::Primitive:
      case VpxItemType::HitTarget:
         if (havePos) { item.x = px; item.y = py; item.hasPos = true; }
         break;
      case VpxItemType::Flasher:
         if (haveFlasherX && haveFlasherY) { item.x = fx; item.y = fy; item.hasPos = true; }
         else if (dragPoints > 0) { item.x = sx / dragPoints; item.y = sy / dragPoints; item.hasPos = true; }
         break;
      case VpxItemType::Surface:
      case VpxItemType::Ramp:
      case VpxItemType::Rubber:
         if (dragPoints > 0) { item.x = sx / dragPoints; item.y = sy / dragPoints; item.hasPos = true; }
         break;
      default:
         if (haveCenter) { item.x = cx; item.y = cy; item.hasPos = true; }
         else if (dragPoints > 0) { item.x = sx / dragPoints; item.y = sy / dragPoints; item.hasPos = true; }
         break;
      }
      if (item.type != static_cast<int>(VpxItemType::Light) && item.type != static_cast<int>(VpxItemType::Flasher))
         item.hasColor = false;
      if (item.name.empty())
         continue;
      m_byName[ToLower(item.name)] = items.size();
      items.push_back(std::move(item));
   }
   if (withPlayfieldImage && !playfieldImage.empty())
   {
      // image streams start with their NAME record: read the start of each, then the whole matching one
      for (uint32_t entry : imageStreams)
      {
         if (!cf.ReadStream(entry, buf, 4096))
            continue;
         std::string name;
         ForEachRecord(buf, 0, [&](const Record& r) {
            if (r.tag == "NAME")
            {
               name = NarrowString(r);
               return false;
            }
            return true;
         });
         if (!IEquals(name, playfieldImage) || !cf.ReadStream(entry, buf))
            continue;
         bool inFile = false;
         ForEachRecord(buf, 0, [&](const Record& r) {
            if (r.tag == "JPEG")
               inFile = true;
            else if (inFile && r.tag == "DATA")
            {
               playfieldImageData.assign(r.data, r.data + r.size);
               return false;
            }
            return true;
         });
         break;
      }
   }
   if (items.empty())
   {
      error = PathToUtf8(path) + ": no table elements found";
      return false;
   }
   return true;
}

const VpxItem* VpxTable::Find(const std::string& name) const
{
   const auto it = m_byName.find(ToLower(name));
   return it == m_byName.end() ? nullptr : &items[it->second];
}

bool VpxTable::Normalized(const VpxItem& item, float& nx, float& ny) const
{
   if (!item.hasPos)
      return false;
   nx = (item.x - left) / (right - left);
   ny = (item.y - top) / (bottom - top);
   // elements far outside the playfield (backglass helpers, parked objects) have no useful position
   return nx > -0.1f && nx < 1.1f && ny > -0.1f && ny < 1.1f;
}

} // namespace teensyfx
