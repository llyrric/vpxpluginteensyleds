// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/TeensyDriver.h"
#include "teensyfx/Log.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace teensyfx {

using namespace std::chrono_literals;

TeensyDriver::TeensyDriver() = default;

TeensyDriver::~TeensyDriver()
{
   Disconnect(false);
}

void TeensyDriver::Fail(const std::string& error)
{
   m_lastError = error;
   LogWarn("Teensy " + m_portName + ": " + error);
}

bool TeensyDriver::Connect(const std::string& port, const std::array<int, kOutputs>& outputLengths)
{
   Disconnect(false);
   m_portName = port;
   m_lengths = outputLengths;
   m_info = {};
   m_lastError.clear();
   for (auto& v : m_lastSent)
      v.clear();

   int stride = 0;
   for (int len : m_lengths)
      stride = std::max(stride, len);
   if (stride <= 0)
   {
      Fail("no LEDs configured on any output");
      return false;
   }

   m_port = SerialPort::Create();
   // The baud rate is irrelevant for the Teensy USB serial port; DTR off like DOF
   if (!m_port->Open(port, 9600, false))
   {
      Fail(m_port->LastError());
      m_port.reset();
      return false;
   }
   std::this_thread::sleep_for(50ms);
   m_port->Flush();

   if (!Handshake())
   {
      m_port->Close();
      m_port.reset();
      return false;
   }

   // Max LEDs per output: 'M' -> hi lo 'A'
   std::vector<uint8_t> reply;
   if (!Command({ 'M' }, &reply, 3) || reply[2] != 'A')
   {
      Fail("no valid answer to the max LED query ('M')");
      Disconnect(false);
      return false;
   }
   m_info.maxLedsPerOutput = reply[0] * 256 + reply[1];
   if (stride > m_info.maxLedsPerOutput)
   {
      Fail("layout needs " + std::to_string(stride) + " LEDs on one output, the firmware supports " + std::to_string(m_info.maxLedsPerOutput));
      Disconnect(false);
      return false;
   }

   // Firmware version: 'V' -> major minor 'A' (older firmwares answer 'N')
   if (Command({ 'V' }, &reply, 1))
   {
      if (reply[0] != 'N')
      {
         std::vector<uint8_t> rest;
         rest.resize(2);
         if (m_port->Read(rest.data(), 2, kTimeoutMs) == 2 && rest[1] == 'A')
         {
            m_info.firmwareMajor = reply[0];
            m_info.firmwareMinor = rest[0];
         }
      }
   }

   // Configure the channel stride: 'L' hi lo -> 'A'
   if (!Command({ 'L', static_cast<uint8_t>(stride >> 8), static_cast<uint8_t>(stride & 0xFF) }, nullptr, 0) || !ExpectAck("set length ('L')"))
   {
      Disconnect(false);
      return false;
   }
   m_info.stride = stride;

   m_connected = true;
   if (!Clear())
   {
      Disconnect(false);
      return false;
   }
   LogInfo("Teensy connected on " + port + ": firmware " + std::to_string(m_info.firmwareMajor) + "." + std::to_string(m_info.firmwareMinor) + ", max " + std::to_string(m_info.maxLedsPerOutput)
      + " LEDs/output, stride " + std::to_string(stride));
   return true;
}

bool TeensyDriver::Handshake()
{
   // Get the firmware into command mode: send 0x00, a healthy board answers 'N' (or 'A').
   // If anything else comes back, the firmware may be stuck inside a data read: flood zeros to complete it.
   for (int attempt = 0; attempt < 20; attempt++)
   {
      const uint8_t zero = 0;
      if (!m_port->Write(&zero, 1, kTimeoutMs))
      {
         Fail("cannot write to the port: " + m_port->LastError());
         return false;
      }
      const int b = m_port->ReadByte(50);
      if (b == 'A' || b == 'N')
      {
         std::this_thread::sleep_for(20ms);
         m_port->Flush();
         return true;
      }
      if (b >= 0)
         Resync();
      else if (attempt == 2 && FlushStuckRead())
         return true;
   }
   Fail("no answer from the controller (is it a Teensy running the TeensyStripController firmware?)");
   return false;
}

// A firmware left inside a pixel read (the host stopped in the middle of a frame) stays silent: it waits
// for up to stride x outputs x 3 bytes. Zeros complete the read (black pixels), then each zero gets an answer.
bool TeensyDriver::FlushStuckRead()
{
   const std::vector<uint8_t> zeros(1000, 0);
   for (int chunk = 0; chunk < 40; chunk++) // 40000 bytes: more than the largest read (1100 LEDs x 8 outputs x 3)
   {
      if (!m_port->Write(zeros, 1000))
         return false;
      const int b = m_port->ReadByte(30);
      if (b == 'A' || b == 'N')
      {
         LogInfo("Teensy " + m_portName + ": the controller was stuck in an unfinished frame, recovered");
         std::this_thread::sleep_for(50ms);
         m_port->Flush();
         return true;
      }
   }
   return false;
}

void TeensyDriver::Resync()
{
   if (!m_port)
      return;
   const std::vector<uint8_t> zeros(3000, 0);
   m_port->Write(zeros, 1000);
   std::this_thread::sleep_for(50ms);
   m_port->Flush();
}

bool TeensyDriver::Command(const std::vector<uint8_t>& bytes, std::vector<uint8_t>* reply, size_t replySize)
{
   if (!m_port || !m_port->Write(bytes, kTimeoutMs))
   {
      Fail("write failed: " + (m_port ? m_port->LastError() : std::string("port closed")));
      return false;
   }
   if (reply)
   {
      reply->assign(replySize, 0);
      if (replySize > 0 && m_port->Read(reply->data(), replySize, kTimeoutMs) != static_cast<int>(replySize))
      {
         Fail("timeout waiting for the answer to '" + std::string(1, static_cast<char>(bytes[0])) + "'");
         return false;
      }
   }
   return true;
}

bool TeensyDriver::ExpectAck(const char* what)
{
   const int b = m_port ? m_port->ReadByte(kTimeoutMs) : -1;
   if (b == 'A')
      return true;
   Fail(std::string(what) + (b < 0 ? ": no answer" : b == 'N' ? ": refused by the controller" : ": unexpected answer " + std::to_string(b)));
   return false;
}

bool TeensyDriver::SendFrame(const std::array<std::vector<uint8_t>, kOutputs>& data, bool force)
{
   if (!m_connected)
      return false;
   const auto start = std::chrono::steady_clock::now();
   // Each command waits for its acknowledgment before the next one is sent: sending ahead (pipelining)
   // was measured to lose data intermittently with firmware 1.2. To keep the number of USB round trips
   // low, all changed outputs are sent with a single 'R' command: output buffers are contiguous in the
   // firmware (output i starts at i * stride), so one range covers them, the unused tail of shorter
   // outputs being filled with zeros. A frame is then 2 round trips ('R' + 'O') instead of outputs + 1.
   int firstChanged = -1, lastChanged = -1;
   for (int i = 0; i < kOutputs; i++)
   {
      const int len = m_lengths[i];
      if (len <= 0)
         continue;
      if (data[i].size() != static_cast<size_t>(len) * 3)
      {
         Fail("internal error: output " + std::to_string(i + 1) + " frame size mismatch");
         return false;
      }
      if (force || data[i] != m_lastSent[i])
      {
         if (firstChanged < 0)
            firstChanged = i;
         lastChanged = i;
      }
   }
   // Nothing changed: no 'O' either. Each 'O' makes the firmware send the whole chain again, and on long chains
   // (matrix panels) every resend is a chance for a corrupted bit, which shows as flicker on a still picture.
   // DOF also only sends on changes.
   if (firstChanged < 0)
   {
      m_lastFrameMs = 0.0;
      return true;
   }
   if (m_perOutput)
   {
      for (int i = firstChanged; i <= lastChanged; i++)
      {
         if (m_lengths[i] <= 0 || (!force && data[i] == m_lastSent[i]))
            continue;
         const int first = i * m_info.stride;
         const int count = m_lengths[i];
         m_packet.assign(5, 0);
         m_packet[0] = 'R';
         m_packet[1] = static_cast<uint8_t>(first >> 8);
         m_packet[2] = static_cast<uint8_t>(first & 0xFF);
         m_packet[3] = static_cast<uint8_t>(count >> 8);
         m_packet[4] = static_cast<uint8_t>(count & 0xFF);
         m_packet.insert(m_packet.end(), data[i].begin(), data[i].end());
         if (!m_port->Write(m_packet, kTimeoutMs) || !ExpectAck("pixel data ('R')"))
         {
            Resync();
            Disconnect(false);
            return false;
         }
      }
   }
   else
   {
      const int first = firstChanged * m_info.stride;
      const int count = (lastChanged - firstChanged) * m_info.stride + m_lengths[lastChanged];
      m_packet.assign(5 + static_cast<size_t>(count) * 3, 0);
      m_packet[0] = 'R';
      m_packet[1] = static_cast<uint8_t>(first >> 8);
      m_packet[2] = static_cast<uint8_t>(first & 0xFF);
      m_packet[3] = static_cast<uint8_t>(count >> 8);
      m_packet[4] = static_cast<uint8_t>(count & 0xFF);
      for (int i = firstChanged; i <= lastChanged; i++)
         if (m_lengths[i] > 0)
            std::copy(data[i].begin(), data[i].end(), m_packet.begin() + 5 + static_cast<ptrdiff_t>((i - firstChanged) * m_info.stride) * 3);
      if (!m_port->Write(m_packet, kTimeoutMs) || !ExpectAck("pixel data ('R')"))
      {
         Resync();
         Disconnect(false);
         return false;
      }
   }
   if (!m_port->Write(std::vector<uint8_t> { 'O' }, kTimeoutMs) || !ExpectAck("output ('O')"))
   {
      Resync();
      Disconnect(false);
      return false;
   }
   for (int i = 0; i < kOutputs; i++)
      if (m_lengths[i] > 0)
         m_lastSent[i] = data[i];
   m_framesSent++;
   m_lastFrameMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
   return true;
}

bool TeensyDriver::Clear()
{
   if (!m_connected || !m_port)
      return false;
   if (!Command({ 'C' }, nullptr, 0) || !ExpectAck("clear ('C')"))
      return false;
   if (!Command({ 'O' }, nullptr, 0) || !ExpectAck("output ('O')"))
      return false;
   for (int i = 0; i < kOutputs; i++)
      m_lastSent[i].assign(static_cast<size_t>(std::max(0, m_lengths[i])) * 3, 0);
   return true;
}

void TeensyDriver::Disconnect(bool clearLeds)
{
   if (m_connected && clearLeds)
      Clear();
   m_connected = false;
   if (m_port)
   {
      m_port->Close();
      m_port.reset();
   }
}

} // namespace teensyfx
