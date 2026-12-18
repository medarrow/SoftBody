// Settings, stored in Physics.ini next to WoW.exe (read once from SoftBody.ini when Physics.ini is missing).
//  - numeric keys "section.key" (general.*, foliage.*, debug.*), readable/settable from Lua;
//  - [foliage] match / exclude lists (model path substrings);
//  - any number of [jiggle:Name] rule sections that pick bones of matching models.
#pragma once

#include <string>
#include <vector>

namespace px::cfg {

struct Key {
  const char* name;     // "section.key"
  double def;           // default
  double min, max;      // clamp range
  const char* comment;  // written to the ini
  double value;
};

enum class Mode { Spring = 0, Chain = 1 };

// One jiggle rule: the bones of every model whose path contains one of `models`.
struct Rule {
  std::string name;
  std::vector<std::string> models;  // lower case, '\' separators; "*" matches any model
  std::vector<int> bones;           // bone indices
  std::vector<int> keyBones;        // key bone ids (KeyBoneLookup), resolved per model
  Mode mode = Mode::Spring;
  float stiffness = 6.0f;           // Hz: how fast the bone springs back
  float damping = 0.25f;            // 0..1+: 1 = no overshoot, low = wobbly
  float strength = 1.0f;            // scales the displacement
  float maxOffset = 0.12f;          // yards (times the model's scale); chain: max angle in radians
  float gravity = 0.0f;             // yards/s^2 extra sag pulling down while moving
  bool children = true;             // move the bone's descendants with it
  bool enabled = true;
};

struct Values {
  bool enabled;
  bool characters;   // jiggle rules
  bool foliage;      // bending plants
  bool grass;        // ground clutter (detail doodads)
  int grassXform;      // Gx transform stack holding the chunk's world matrix while grass draws
  bool grassCamRel;    // that matrix is camera-relative (add the camera position)
  double grassRadius, grassPush, grassStiffness, grassDamping, grassMaxBend;
  double distance;   // yards from the camera beyond which nothing is simulated
  double timeScale;
  double folRadius, folPush, folStiffness, folDamping, folMaxBend, folWind, folWindSpeed, folWindDir;
  double folMaxHeight; // yards: only models whose bounding height is under this bend
  bool folPlayerOnly;  // only the player pushes plants (else every character and creature nearby)
  bool debugLog;
  std::vector<std::string> folMatch, folExclude;
  std::vector<Rule> rules;
};

extern Values v;
extern volatile long generation;  // bumped on every change, so caches can rebuild

bool load();          // reads Physics.ini (else SoftBody.ini, then saves Physics.ini; else writes defaults)
bool save();
void resetDefaults();
bool get(const char* name, double& out);
bool set(const char* name, double value);  // clamps; refreshes `v`
int count();
const Key& at(int i);
const std::string& iniPath();

// Lower-cases and turns '/' into '\'.
std::string normPath(const std::string& s);

}  // namespace px::cfg
