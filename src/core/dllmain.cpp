// physics.dll: soft body bones, bending plants and grass (rigid bodies and water to come) for the WoW 1.12.1
// (5875) client. Loaded like nampower / UnitXP_SP3 through VanillaFixes' dlls.txt.
//
// core/      startup, settings, log, Lua API, and the model pass (CM2Model::Animate hook) modules plug into
// softbody/  jiggle rules on character and creature bones
// foliage/   bushes and plants lean away from characters
// grass/     ground clutter bends around characters

#include "MinHook.h"
#include "common.h"
#include "config.h"
#include "foliage.h"
#include "grass.h"
#include "models.h"
#include "detail.h"
#include "sizes.h"
#include "softbody.h"

namespace px::lua {
bool installHooks();
}

namespace {

bool g_installed = false;

// Every hook target must start with a normal prologue or with another hook DLL's jump.
bool knownBuild() {
  const uintptr_t targets[] = {px::addr::M2ModelAnimate, px::addr::WeatherUpdate, px::addr::CheckFunctionPointer, 0x6B2600, 0x6B2D60};
  for (uintptr_t t : targets) {
    uint8_t b = *reinterpret_cast<const uint8_t*>(t);
    if (b != 0x55 && b != 0xE9) {
      PX_LOG("startup: 0x%08X starts with 0x%02X - not the 1.12.1 (5875) client; physics.dll stays off", (unsigned)t, b);
      return false;
    }
  }
  return true;
}

// SoftBody.dll is the earlier, soft-body-only build of this DLL: with both loaded every bone would jiggle twice.
bool otherCopyLoaded() {
  if (!GetModuleHandleA("SoftBody.dll")) return false;
  PX_LOG("startup: SoftBody.dll is loaded too - physics.dll stays off. Remove SoftBody.dll from dlls.txt.");
  return true;
}

void start() {
  px::logInit(px::gameDir() + "Physics.log");
  PX_LOG("physics.dll %s loaded", PHYSICS_VERSION);
  px::cfg::load();
  if (!knownBuild() || otherCopyLoaded()) return;
  MH_STATUS st = MH_Initialize();
  if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
    PX_LOG("startup: MinHook failed to start");
    return;
  }
  px::sizes::registerModule();  // before the soft body module: it swings the resized bones
  px::softbody::registerModule();
  px::foliage::registerModule();
  px::models::installHooks();
  px::grass::installHooks();
  px::lua::installHooks();
  px::detail::installHooks();
  if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
    PX_LOG("startup: hooks could not be enabled");
    return;
  }
  g_installed = true;
  PX_LOG("startup: ready");
}

void stop() {
  if (!g_installed) return;
  px::detail::restoreAll();  // our meshes live in this DLL's memory
  MH_DisableHook(MH_ALL_HOOKS);
  MH_Uninitialize();
  g_installed = false;
  PX_LOG("unloaded");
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
