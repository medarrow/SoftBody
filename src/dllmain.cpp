// SoftBody: jiggle / soft-body bones and bending plants for the WoW 1.12.1 (5875) client.
// Loaded like nampower / UnitXP_SP3 through VanillaFixes' dlls.txt.

#include "MinHook.h"
#include "common.h"
#include "config.h"
#include "grass.h"
#include "physics.h"

namespace sb::lua {
bool installHooks();
}

namespace {

bool g_installed = false;

// Every hook target must start with a normal prologue or with another hook DLL's jump.
bool knownBuild() {
  const uintptr_t targets[] = {sb::addr::M2ModelAnimate, sb::addr::WeatherUpdate, sb::addr::CheckFunctionPointer, 0x6B2600, 0x6B2D60};
  for (uintptr_t t : targets) {
    uint8_t b = *reinterpret_cast<const uint8_t*>(t);
    if (b != 0x55 && b != 0xE9) {
      SB_LOG("startup: 0x%08X starts with 0x%02X - not the 1.12.1 (5875) client; SoftBody stays off", (unsigned)t, b);
      return false;
    }
  }
  return true;
}

void start() {
  sb::logInit(sb::gameDir() + "SoftBody.log");
  SB_LOG("SoftBody %s loaded", SOFTBODY_VERSION);
  sb::cfg::load();
  if (!knownBuild()) return;
  MH_STATUS st = MH_Initialize();
  if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
    SB_LOG("startup: MinHook failed to start");
    return;
  }
  sb::phys::installHooks();
  sb::grass::installHooks();
  sb::lua::installHooks();
  if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
    SB_LOG("startup: hooks could not be enabled");
    return;
  }
  g_installed = true;
  SB_LOG("startup: ready");
}

void stop() {
  if (!g_installed) return;
  MH_DisableHook(MH_ALL_HOOKS);
  MH_Uninitialize();
  g_installed = false;
  SB_LOG("unloaded");
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(module);
    start();
  } else if (reason == DLL_PROCESS_DETACH && reserved == nullptr) {
    stop();
  }
  return TRUE;
}
