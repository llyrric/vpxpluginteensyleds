// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - minimal blocking serial port with timeouts (Win32 and POSIX implementations)
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace teensyfx {

class SerialPort
{
public:
   virtual ~SerialPort() = default;

   // name: "COM3" on Windows, "/dev/ttyACM0" on Linux, "/dev/cu.usbmodemXXXX" on macOS
   virtual bool Open(const std::string& name, int baudRate, bool dtr) = 0;
   virtual void Close() = 0;
   [[nodiscard]] virtual bool IsOpen() const = 0;

   // Writes all bytes or fails (returns false on error/timeout)
   virtual bool Write(const uint8_t* data, size_t size, int timeoutMs) = 0;
   // Reads up to size bytes, waiting at most timeoutMs for the first byte and the rest. Returns bytes read, -1 on error
   virtual int Read(uint8_t* data, size_t size, int timeoutMs) = 0;
   // Number of bytes waiting in the input buffer (0 if unknown)
   virtual size_t Available() = 0;
   // Discard pending input and output
   virtual void Flush() = 0;

   [[nodiscard]] virtual std::string LastError() const = 0;

   bool Write(const std::vector<uint8_t>& data, int timeoutMs) { return Write(data.data(), data.size(), timeoutMs); }
   // Reads exactly one byte, returns -1 on timeout/error
   int ReadByte(int timeoutMs)
   {
      uint8_t b = 0;
      return Read(&b, 1, timeoutMs) == 1 ? b : -1;
   }

   static std::unique_ptr<SerialPort> Create();
   // Lists candidate port names on this machine (best effort)
   static std::vector<std::string> Enumerate();
};

} // namespace teensyfx
