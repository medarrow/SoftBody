// Who a model belongs to: the player, the player's group, other players, or NPCs and creatures. Refreshed a few
// times a second on the main thread by walking the visible units (ClntObjMgr) and reading each unit's model.
#pragma once

#include <cstdint>
#include <string>

namespace px::units {

enum Who : uint8_t { Unknown = 0, Self = 1, Group = 2, Player = 4, Npc = 8 };

void tick();                      // main thread (the Lua tick hook): refreshes the model -> who map
uint8_t whoOf(uintptr_t model);   // under models::lock(); Unknown if the model is no unit's (UI models, doodads)

// Debug: scans the visible units for pointers to recently animated models; returns a report and the best offset.
std::string findModelOffset(int& bestOffset);
int counts(int out[4]);
std::string modelPath(const char* unitToken);
uintptr_t modelPtr(const char* unitToken);     // that unit's CM2Model* (0 if none); main thread  // "player", "target", ...: that unit's model file ("" if none)           // models per class in the map (Self, Group, Player, Npc); returns units seen

}  // namespace px::units
