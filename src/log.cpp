#include <cstdarg>
#include <cstdio>

#include "common.h"

namespace sb {

namespace {
FILE* g_log = nullptr;
CRITICAL_SECTION g_cs;
bool g_csInit = false;
}  // namespace

const std::string& gameDir() {
  static std::string dir;
  if (dir.empty()) {
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    dir.assign(path, n);
    size_t slash = dir.find_last_of("\\/");
    dir = slash == std::string::npos ? std::string() : dir.substr(0, slash + 1);
  }
  return dir;
}

void logInit(const std::string& path) {
  if (!g_csInit) {
    InitializeCriticalSection(&g_cs);
    g_csInit = true;
  }
  std::string old = path.substr(0, path.size() - 4) + ".old.log";
  MoveFileExA(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
  g_log = std::fopen(path.c_str(), "wb");
}

void logf(const char* fmt, ...) {
  if (!g_log) return;
  EnterCriticalSection(&g_cs);
  SYSTEMTIME t;
  GetLocalTime(&t);
  std::fprintf(g_log, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(g_log, fmt, ap);
  va_end(ap);
  std::fputs("\r\n", g_log);
  std::fflush(g_log);
  LeaveCriticalSection(&g_cs);
}


}  // namespace sb
