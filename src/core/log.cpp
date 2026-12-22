#include <cstdarg>
#include <cstdio>

#include "common.h"

namespace px {

namespace {
FILE* g_log = nullptr;
std::string g_path;
volatile bool g_verbose = false;  // debug.log
bool g_failed = false;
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
  g_path = path;
}

void logVerbose(bool on) { g_verbose = on; }

namespace {
void write(const char* fmt, va_list ap) {
  if (!g_csInit) return;
  EnterCriticalSection(&g_cs);
  SYSTEMTIME t;
  GetLocalTime(&t);
  if (!g_log && !g_failed) {  // first line of this session: keep the previous log as .old.log
    std::string old = g_path.substr(0, g_path.size() - 4) + ".old.log";
    MoveFileExA(g_path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
    g_log = std::fopen(g_path.c_str(), "wb");
    g_failed = !g_log;
    if (g_log) std::fprintf(g_log, "physics.dll %s, %04d-%02d-%02d\r\n", PHYSICS_VERSION, t.wYear, t.wMonth, t.wDay);
  }
  if (g_log) {
    std::fprintf(g_log, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    std::vfprintf(g_log, fmt, ap);
    std::fputs("\r\n", g_log);
    std::fflush(g_log);
  }
  LeaveCriticalSection(&g_cs);
}
}  // namespace

void logf(const char* fmt, ...) {
  if (!g_verbose) return;
  va_list ap;
  va_start(ap, fmt);
  write(fmt, ap);
  va_end(ap);
}

void logAlways(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  write(fmt, ap);
  va_end(ap);
}

}  // namespace px
