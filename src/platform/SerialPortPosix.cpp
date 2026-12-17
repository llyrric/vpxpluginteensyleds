// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/SerialPort.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <algorithm>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

namespace teensyfx {

namespace {

speed_t ToSpeed(int baud)
{
   switch (baud)
   {
   case 9600: return B9600;
   case 19200: return B19200;
   case 38400: return B38400;
   case 57600: return B57600;
   case 115200: return B115200;
   default: return B115200; // USB CDC ignores the rate
   }
}

class SerialPortPosix final : public SerialPort
{
public:
   ~SerialPortPosix() override { Close(); }

   bool Open(const std::string& name, int baudRate, bool dtr) override
   {
      Close();
      m_fd = ::open(name.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
      if (m_fd < 0)
      {
         m_lastError = "cannot open " + name + ": " + std::strerror(errno);
         return false;
      }
      if (ioctl(m_fd, TIOCEXCL) != 0)
      {
         m_lastError = "cannot get exclusive access to " + name;
         Close();
         return false;
      }
      termios tio {};
      if (tcgetattr(m_fd, &tio) != 0)
      {
         m_lastError = std::string("tcgetattr failed: ") + std::strerror(errno);
         Close();
         return false;
      }
      cfmakeraw(&tio);
      tio.c_cflag |= CLOCAL | CREAD;
      tio.c_cflag &= ~(CRTSCTS | CSTOPB | PARENB);
      tio.c_cflag = (tio.c_cflag & ~CSIZE) | CS8;
      tio.c_cc[VMIN] = 0;
      tio.c_cc[VTIME] = 0;
      cfsetispeed(&tio, ToSpeed(baudRate));
      cfsetospeed(&tio, ToSpeed(baudRate));
      if (tcsetattr(m_fd, TCSANOW, &tio) != 0)
      {
         m_lastError = std::string("tcsetattr failed: ") + std::strerror(errno);
         Close();
         return false;
      }
      int status = 0;
      if (ioctl(m_fd, TIOCMGET, &status) == 0)
      {
         if (dtr) status |= TIOCM_DTR; else status &= ~TIOCM_DTR;
         status &= ~TIOCM_RTS;
         ioctl(m_fd, TIOCMSET, &status);
      }
      Flush();
      return true;
   }

   void Close() override
   {
      if (m_fd >= 0)
      {
         ::close(m_fd);
         m_fd = -1;
      }
   }

   [[nodiscard]] bool IsOpen() const override { return m_fd >= 0; }

   bool Write(const uint8_t* data, size_t size, int timeoutMs) override
   {
      if (m_fd < 0) return false;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
      size_t done = 0;
      while (done < size)
      {
         const ssize_t n = ::write(m_fd, data + done, size - done);
         if (n > 0) { done += static_cast<size_t>(n); continue; }
         if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
         {
            m_lastError = std::string("write failed: ") + std::strerror(errno);
            return false;
         }
         if (!WaitFd(false, deadline))
         {
            m_lastError = "write timeout";
            return false;
         }
      }
      return true;
   }

   int Read(uint8_t* data, size_t size, int timeoutMs) override
   {
      if (m_fd < 0) return -1;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
      size_t done = 0;
      while (done < size)
      {
         const ssize_t n = ::read(m_fd, data + done, size - done);
         if (n > 0) { done += static_cast<size_t>(n); continue; }
         if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
         {
            m_lastError = std::string("read failed: ") + std::strerror(errno);
            return -1;
         }
         if (!WaitFd(true, deadline))
            break;
      }
      return static_cast<int>(done);
   }

   size_t Available() override
   {
      int n = 0;
      if (m_fd < 0 || ioctl(m_fd, FIONREAD, &n) != 0) return 0;
      return static_cast<size_t>(std::max(0, n));
   }

   void Flush() override
   {
      if (m_fd >= 0)
         tcflush(m_fd, TCIOFLUSH);
   }

   [[nodiscard]] std::string LastError() const override { return m_lastError; }

private:
   bool WaitFd(bool forRead, std::chrono::steady_clock::time_point deadline)
   {
      const auto now = std::chrono::steady_clock::now();
      if (now >= deadline) return false;
      const auto us = std::chrono::duration_cast<std::chrono::microseconds>(deadline - now).count();
      timeval tv { static_cast<time_t>(us / 1000000), static_cast<suseconds_t>(us % 1000000) };
      fd_set set;
      FD_ZERO(&set);
      FD_SET(m_fd, &set);
      const int r = forRead ? select(m_fd + 1, &set, nullptr, nullptr, &tv) : select(m_fd + 1, nullptr, &set, nullptr, &tv);
      return r > 0;
   }

   int m_fd = -1;
   std::string m_lastError;
};

} // namespace

std::unique_ptr<SerialPort> SerialPort::Create() { return std::make_unique<SerialPortPosix>(); }

std::vector<std::string> SerialPort::Enumerate()
{
   std::vector<std::string> ports;
   std::error_code ec;
   for (const auto& entry : std::filesystem::directory_iterator("/dev", ec))
   {
      const std::string name = entry.path().filename().string();
      if (name.rfind("ttyACM", 0) == 0 || name.rfind("ttyUSB", 0) == 0 || name.rfind("cu.usbmodem", 0) == 0)
         ports.push_back(entry.path().string());
   }
   std::sort(ports.begin(), ports.end());
   return ports;
}

} // namespace teensyfx
