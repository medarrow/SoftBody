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

// Rule categories: each has cat.<name>.enabled / strength / stiffness / damping / maxOffset keys, and its own
// Subtle -> Bouncy direction for general.bounce.
enum Category { Chest, Belly, Hair, Ears, Tail, Cloth, Other, kCategories };
const char* categoryName(int c);
int categoryFromName(const std::string& s);  // -1 if unknown
int guessCategory(const std::string& ruleName);

// One jiggle rule: the bones of every model whose path contains one of `models`.
struct Rule {
  std::string name;
  std::vector<std::string> models;  // lower case, '\' separators; "*" matches any model
  int category = Other;
  std::vector<int> bones;           // bone indices
  std::vector<float> boneWeights;   // per bone: scales its swing (0 = off); "bones=9,10:0.5"
  std::vector<int> keyBones;        // key bone ids (KeyBoneLookup), resolved per model
  std::vector<float> keyWeights;
  Mode mode = Mode::Spring;
  float stiffness = 6.0f;           // Hz: how fast the bone springs back
  float damping = 0.25f;            // 0..1+: 1 = no overshoot, low = wobbly
  float strength = 1.0f;            // scales the displacement
  float maxOffset = 0.12f;          // yards (times the model's scale); chain: max angle in radians
  float gravity = 0.0f;             // yards/s^2 extra sag pulling down while moving
  bool children = true;             // move the bone's descendants with it
  int root = -1;                    // chain: swing about this bone's pivot (for tails made of sibling bones)
  bool enabled = true;
  // after the category multipliers and the bounce slider (refreshed by every change)
  bool effOn = true;
  float effStiffness = 6, effDamping = 0.25f, effStrength = 1, effMaxOffset = 0.12f;
};

// A named set of key values. Built-in ones (Off, Subtle, Natural, Bouncy, Marshmallow) set the module switches
// and the bounce slider; user ones ([preset:Name] in the ini) hold every key but debug.*.
struct Preset {
  std::string name;
  std::vector<std::pair<std::string, double>> values;
};

// One size rule ([scale:Name] in the ini): makes bones of matching models bigger or smaller (only on screen).
struct Scale3 {
  float x = 1, y = 1, z = 1;  // along the bone's forward / side / up axes
};
struct ScaleRule {
  std::string name;
  std::vector<std::string> models;  // as Rule::models
  int category = Other;
  std::vector<int> bones;
  std::vector<Scale3> factors;      // per bone, 0.5..2; "bones=9:1.2,10:1.1x1x0.9"
  bool children = true;             // scale the bone's descendants with it (a whole tail)
  bool enabled = true;
};

// One mesh detail rule ([detail:Name]): smooth subdivision of matching models, whole or near chosen bones.
struct DetailRule {
  std::string name;
  std::vector<std::string> models;  // as Rule::models
  std::vector<int> bones;           // empty = the whole model (as many geosets as fit)
  std::vector<int> geosets;         // submesh ids to refine; empty = all
  int level = 1;                    // 0..2
  bool smooth = true;               // false = split triangles only (shape unchanged)
  bool children = true;             // the bones' descendants count too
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
  double bounce;     // 0 = Subtle, 1 = Bouncy (up to 1.5)
  double unitModelOffset;          // CGUnit_C offset of the unit's CM2Model* (0 = unknown: everyone jiggles)
  int whoMask[8];                  // per category: units::Who bits allowed (who.* and cat.<name>.who)
  int maxModels;     // most characters that jiggle at once (the nearest)
  std::string preset;               // last preset applied, "Custom" after a change
  // Performance profiles (Raid, Normal, City): each holds the profile keys; picked by zone when profileMode = Auto.
  std::vector<Preset> profiles;
  std::string profileMode = "Auto";  // "Auto" or a profile name
  std::string activeProfile;         // the one applied now
  std::string context;               // last zone report: "raid", "city" or "normal" (and the zone)
  std::vector<std::string> cities, battlegrounds;  // lower case zone names
  std::vector<Preset> userPresets;
  std::vector<std::string> folMatch, folExclude;
  std::vector<Rule> rules;
  std::vector<ScaleRule> scales;    // [scale:*] sections
  bool sizes = true;                // general.sizes
  std::vector<DetailRule> details;  // [detail:*] sections
  bool detail = true;               // general.detail
};

extern Values v;
extern volatile long generation;  // bumped on every change, so caches can rebuild

bool load();          // reads Physics.ini (else SoftBody.ini, then saves Physics.ini; else writes defaults)
bool save();
void resetDefaults();
bool get(const char* name, double& out);
bool set(const char* name, double value);  // clamps; refreshes `v`
bool setString(const char* name, const char* value);  // non-numeric keys: general.preset, general.profile
// Cancel in the menu: snapshot() when the window opens, restore() puts every value, rule and preset back.
void snapshot();
bool restore();

int count();
const Key& at(int i);
const std::string& iniPath();

// Rules (index into v.rules). setRule takes the ini's rule keys (model, bones, mode, category, ...).
bool setRule(int i, const std::string& key, const std::string& value);
std::string ruleBones(const Rule& r);

// Size rules
std::string scaleBones(const ScaleRule& r);                              // "9:1.2,10:1.1x1x0.9"
bool setScale(int i, const std::string& key, const std::string& value);  // keys as in the ini, or name
int addScale(const std::string& name, const std::string& models);        // returns its index
bool deleteScale(int i);
// Bone picker helper: the size of `bone` in the model whose path is `path`, from the rule named
// "Sizes <file>" (created when needed, for the model's folder). factor < 0 only reads it; 1 removes the bone.
float boneSize(const std::string& path, int bone, float factor);

// Mesh detail rules
std::string joinInts(const std::vector<int>& l);
bool setDetail(int i, const std::string& key, const std::string& value);  // keys as in the ini, or name
int addDetail(const std::string& name, const std::string& models);        // returns its index
bool deleteDetail(int i);
std::string joinList(const std::vector<std::string>& l);

// Presets
int builtinPresetCount();
const Preset* findPreset(const std::string& name);  // built-in or user
std::vector<std::string> presetNames();
bool applyPreset(const std::string& name);
bool savePreset(const std::string& name);    // current values as a user preset (saves the ini)
bool deletePreset(const std::string& name);  // user presets only

// Performance profiles
std::vector<std::string> profileNames();
bool setProfileMode(const std::string& mode);  // "Auto" or a profile name
void zoneReport(const std::string& zone, const std::string& instanceType, int raidMembers);  // picks one in Auto

// Lower-cases and turns '/' into '\'.
std::string normPath(const std::string& s);

}  // namespace px::cfg
