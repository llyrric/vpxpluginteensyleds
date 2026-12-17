// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/SerialPort.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace teensyfx {

namespace {

std::wstring Widen(const std::string& s)
{
   const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
   std::wstring w(n > 0 ? n - 1 : 0, L'\0');
   if (n > 1)
      MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
   return w;
}

std::string ErrorText(DWORD err)
{
   char* buf = nullptr;
   FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, 0, reinterpret_cast<LPSTR>(&buf), 0, nullptr);
   std::string s = buf ? buf : ("error " + std::to_string(err));
   if (buf) LocalFree(buf);
   while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == '.')) s.pop_back();
   return s + " (" + std::to_string(err) + ")";
}

class SerialPortWin32 final : public SerialPort
{
public:
   ~SerialPortWin32() override { Close(); }

   bool Open(const std::string& name, int baudRate, bool dtr) override
   {
      Close();
      // \\.\ prefix is required for COM10 and above, harmless below
      const std::wstring path = L"\\\\.\\" + Widen(name);
      m_handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
      if (m_handle == INVALID_HANDLE_VALUE)
      {
         const DWORD err = GetLastError();
         m_lastError = err == ERROR_ACCESS_DENIED ? "port " + name + " is in use by another program" : "cannot open " + name + ": " + ErrorText(err);
         m_handle = nullptr;
         return false;
      }
      DCB dcb {};
      dcb.DCBlength = sizeof(dcb);
      if (!GetCommState(m_handle, &dcb))
      {
         m_lastError = "GetCommState failed: " + ErrorText(GetLastError());
         Close();
         return false;
      }
      dcb.BaudRate = static_cast<DWORD>(baudRate);
      dcb.ByteSize = 8;
      dcb.Parity = NOPARITY;
      dcb.StopBits = ONESTOPBIT;
      dcb.fBinary = TRUE;
      dcb.fParity = FALSE;
      dcb.fOutxCtsFlow = FALSE;
      dcb.fOutxDsrFlow = FALSE;
      dcb.fDtrControl = dtr ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
      dcb.fRtsControl = RTS_CONTROL_DISABLE;
      dcb.fDsrSensitivity = FALSE;
      dcb.fOutX = FALSE;
      dcb.fInX = FALSE;
      dcb.fNull = FALSE;
      dcb.fAbortOnError = FALSE;
      if (!SetCommState(m_handle, &dcb))
      {
         m_lastError = "SetCommState failed: " + ErrorText(GetLastError());
         Close();
         return false;
      }
      SetupComm(m_handle, 65536, 65536);
      Flush();
      m_currentReadTimeout = -1;
      m_currentWriteTimeout = -1;
      return true;
   }

   void Close() override
   {
      if (m_handle)
      {
         CloseHandle(m_handle);
         m_handle = nullptr;
      }
   }

   [[nodiscard]] bool IsOpen() const override { return m_handle != nullptr; }

   bool Write(const uint8_t* data, size_t size, int timeoutMs) override
   {
      if (!m_handle) return false;
      SetTimeouts(m_currentReadTimeout < 0 ? 100 : m_currentReadTimeout, timeoutMs);
      size_t done = 0;
      while (done < size)
      {
         DWORD written = 0;
         const DWORD chunk = static_cast<DWORD>(std::min<size_t>(size - done, 65536));
         if (!WriteFile(m_handle, data + done, chunk, &written, nullptr))
         {
            m_lastError = "write failed: " + ErrorText(GetLastError());
            return false;
         }
         if (written == 0)
         {
            m_lastError = "write timeout";
            return false;
         }
         done += written;
      }
      return true;
   }

   int Read(uint8_t* data, size_t size, int timeoutMs) override
   {
      if (!m_handle) return -1;
      SetTimeouts(timeoutMs, m_currentWriteTimeout < 0 ? 200 : m_currentWriteTimeout);
      DWORD read = 0;
      if (!ReadFile(m_handle, data, static_cast<DWORD>(size), &read, nullptr))
      {
         m_lastError = "read failed: " + ErrorText(GetLastError());
         return -1;
      }
      return static_cast<int>(read);
   }

   size_t Available() override
   {
      if (!m_handle) return 0;
      DWORD errors = 0;
      COMSTAT stat {};
      if (!ClearCommError(m_handle, &errors, &stat))
         return 0;
      return stat.cbInQue;
   }

   void Flush() override
   {
      if (m_handle)
         PurgeComm(m_handle, PURGE_RXCLEAR | PURGE_TXCLEAR | PURGE_RXABORT | PURGE_TXABORT);
   }

   [[nodiscard]] std::string LastError() const override { return m_lastError; }

private:
   void SetTimeouts(int readMs, int writeMs)
   {
      if (readMs == m_currentReadTimeout && writeMs == m_currentWriteTimeout)
         return;
      COMMTIMEOUTS t {};
      // Return as soon as the requested bytes arrived, or when readMs elapsed overall
      t.ReadIntervalTimeout = 0;
      t.ReadTotalTimeoutMultiplier = 0;
      t.ReadTotalTimeoutConstant = static_cast<DWORD>(std::max(1, readMs));
      t.WriteTotalTimeoutMultiplier = 0;
      t.WriteTotalTimeoutConstant = static_cast<DWORD>(std::max(1, writeMs));
      SetCommTimeouts(m_handle, &t);
      m_currentReadTimeout = readMs;
      m_currentWriteTimeout = writeMs;
   }

   HANDLE m_handle = nullptr;
   std::string m_lastError;
   int m_currentReadTimeout = -1;
   int m_currentWriteTimeout = -1;
};

} // namespace

std::unique_ptr<SerialPort> SerialPort::Create() { return std::make_unique<SerialPortWin32>(); }

std::vector<std::string> SerialPort::Enumerate()
{
   std::vector<std::string> ports;
   HKEY key = nullptr;
   if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &key) != ERROR_SUCCESS)
      return ports;
   for (DWORD i = 0;; i++)
   {
      wchar_t name[256];
      DWORD nameLen = 256;
      wchar_t value[256];
      DWORD valueLen = sizeof(value);
      DWORD type = 0;
      if (RegEnumValueW(key, i, name, &nameLen, nullptr, &type, reinterpret_cast<LPBYTE>(value), &valueLen) != ERROR_SUCCESS)
         break;
      if (type != REG_SZ)
         continue;
      const int n = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
      std::string s(n > 0 ? n - 1 : 0, '\0');
      if (n > 1)
         WideCharToMultiByte(CP_UTF8, 0, value, -1, s.data(), n, nullptr, nullptr);
      ports.push_back(s);
   }
   RegCloseKey(key);
   std::sort(ports.begin(), ports.end());
   return ports;
}

} // namespace teensyfx
