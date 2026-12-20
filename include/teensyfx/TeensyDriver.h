// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - driver for Teensy boards running the DirectOutput "TeensyStripController" firmware
// (OctoWS2811 based, 8 parallel outputs).
//
// Wire protocol (firmware v1.x, all 16 bit values big-endian):
//   0x00 / unknown     -> 'N'                       (used for resync: a healthy board answers 'N')
//   'M'                -> maxHi maxLo 'A'           max LEDs per output (1100 on stock firmware)
//   'L' lenHi lenLo    -> 'A' | 'N'                 configured LEDs per output = channel stride
//   'R' firstHi firstLo cntHi cntLo + cnt*3 bytes -> 'A' | 'N'   set pixels (index = output * stride + offset)
//   'O'                -> 'A'                       show (ACKed after the transfer to the LEDs)
//   'C'                -> 'A'                       clear buffer (no show)
//   'V'                -> major minor 'A'           firmware version
// The firmware does not reorder colors (WS2811_RGB): bytes are sent in the strip's wire color order.
// On 'N' after 'R' the firmware did not consume the pixel bytes: the stream must be resynced by
// flooding zero bytes.
#pragma once

#include "teensyfx/SerialPort.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace teensyfx {

class TeensyDriver
{
public:
   static constexpr int kOutputs = 8;

   struct Info
   {
      int maxLedsPerOutput = 0;
      int firmwareMajor = 0;
      int firmwareMinor = 0;
      int stride = 0; // configured LEDs per output
   };

   TeensyDriver();
   ~TeensyDriver();

   // Opens the port and configures the board for the given output lengths (LED count per output, 0 = unused)
   bool Connect(const std::string& port, const std::array<int, kOutputs>& outputLengths);
   void Disconnect(bool clearLeds = true);
   [[nodiscard]] bool IsConnected() const { return m_connected; }
   [[nodiscard]] const Info& GetInfo() const { return m_info; }
   [[nodiscard]] const std::string& LastError() const { return m_lastError; }
   [[nodiscard]] const std::string& PortName() const { return m_portName; }

   // Sends one frame: data holds, for each output, outputLengths[i]*3 bytes already in wire color order.
   // The range of outputs whose data changed is sent as one 'R' command (waiting for its ack), then 'O'.
   // Returns false on a communication failure (the driver then disconnects; call Connect again to retry).
   bool SendFrame(const std::array<std::vector<uint8_t>, kOutputs>& data, bool force = false);

   // Diagnostics: send each changed output with its own 'R' command, as DOF does (slower)
   void SetPerOutputCommands(bool on) { m_perOutput = on; }

   // Turns all LEDs off immediately
   bool Clear();

   // Stats
   [[nodiscard]] uint64_t FramesSent() const { return m_framesSent; }
   [[nodiscard]] double LastFrameMs() const { return m_lastFrameMs; }

private:
   bool Handshake();
   bool Command(const std::vector<uint8_t>& bytes, std::vector<uint8_t>* reply, size_t replySize);
   bool ExpectAck(const char* what);
   void Resync();
   bool FlushStuckRead();
   void Fail(const std::string& error);

   std::unique_ptr<SerialPort> m_port;
   std::string m_portName;
   std::array<int, kOutputs> m_lengths {};
   std::array<std::vector<uint8_t>, kOutputs> m_lastSent;
   std::vector<uint8_t> m_packet;
   Info m_info;
   bool m_connected = false;
   bool m_perOutput = false;
   std::string m_lastError;
   uint64_t m_framesSent = 0;
   double m_lastFrameMs = 0.0;
   static constexpr int kTimeoutMs = 200;
};

} // namespace teensyfx
