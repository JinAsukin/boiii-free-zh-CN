#include "minidump.hpp"

#include <dbghelp.h>
#include <utils/nt.hpp>
#pragma comment(lib, "dbghelp.lib")

namespace exception {
namespace {
constexpr MINIDUMP_TYPE OUTPUT_MINIDUMP_TYPE = static_cast<MINIDUMP_TYPE>(
    MiniDumpIgnoreInaccessibleMemory | MiniDumpWithHandleData |
    MiniDumpScanMemory | MiniDumpWithProcessThreadData |
    MiniDumpWithFullMemoryInfo | MiniDumpWithThreadInfo |
    MiniDumpWithUnloadedModules | MiniDumpWithDataSegs |
    MiniDumpWithIndirectlyReferencedMemory);

std::string get_temp_filename() {
  char filename[MAX_PATH] = {0};
  char pathname[MAX_PATH] = {0};

  GetTempPathA(sizeof(pathname), pathname);
  GetTempFileNameA(pathname, "ezz-", 0, filename);
  return filename;
}

HANDLE write_dump_to_temp_file(const LPEXCEPTION_POINTERS exceptioninfo) {
  MINIDUMP_EXCEPTION_INFORMATION minidump_exception_info = {
      .ThreadId = GetCurrentThreadId(),
      .ExceptionPointers = exceptioninfo,
      .ClientPointers = FALSE};

  HANDLE file_handle = CreateFileA(
      get_temp_filename().data(), GENERIC_WRITE | GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
      FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);

  if (!MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(),
                         file_handle, OUTPUT_MINIDUMP_TYPE,
                         &minidump_exception_info, nullptr, nullptr)) {
    MessageBoxW(nullptr,
                L"\u521b\u5efa\u5d29\u6e83\u8f6c\u50a8\u65f6\u51fa\u9519\uff01\u70b9\u51fb\u300c\u786e\u5b9a\u300d\u5173\u95ed\u7a0b\u5e8f\u3002",
                L"\u5d29\u6e83\u8f6c\u50a8\u9519\u8bef", MB_OK | MB_ICONERROR);
    TerminateProcess(GetCurrentProcess(), 123);
  }

  return file_handle;
}

std::string read_file(const HANDLE file_handle) {
  FlushFileBuffers(file_handle);
  SetFilePointer(file_handle, 0, nullptr, FILE_BEGIN);

  std::string buffer{};

  DWORD bytes_read = 0;
  char temp_bytes[0x2000];

  do {
    if (!ReadFile(file_handle, temp_bytes, sizeof(temp_bytes), &bytes_read,
                  nullptr)) {
      return {};
    }

    buffer.append(temp_bytes, bytes_read);
  } while (bytes_read == sizeof(temp_bytes));

  return buffer;
}
} // namespace

std::string create_minidump(const LPEXCEPTION_POINTERS exceptioninfo) {
  const utils::nt::handle file_handle = write_dump_to_temp_file(exceptioninfo);
  return read_file(file_handle);
}
} // namespace exception
