#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>

#include "common.h"

namespace px::cfg {

Values v{};
volatile long generation = 1;

namespace {

const Key kBaseKeys[] = {
    {"general.enabled", 1, 0, 1, "1 = physics on, 0 = everything off", 0},
    {"general.bounce", 0, 0, 1.5, "0 = Subtle .. 1 = Bouncy (1.4 = Marshmallow): loosens every category and the plants", 0},
    {"general.maxModels", 60, 1, 200, "most characters that jiggle at once (the nearest ones)", 0},
    {"general.characters", 1, 0, 1, "1 = jiggle rules on character and creature bones", 0},
    {"general.foliage", 1, 0, 1, "1 = bushes, grass and other plants bend away from characters and sway", 0},
    {"general.grass", 1, 0, 1, "1 = ground clutter (grass, small flowers) bends away from characters walking through it", 0},
    {"general.sizes", 1, 0, 1, "1 = [scale:*] size rules make bones bigger or smaller (only on your screen)", 0},
    {"general.detail", 1, 0, 1, "1 = [detail:*] rules add mesh detail (smooth subdivision) to matching models", 0},
    {"general.distance", 60, 5, 300, "yards from the camera beyond which nothing is simulated", 0},
    {"general.timeScale", 1, 0, 4, "speed of the simulation (1 = real time)", 0},
    {"who.self", 1, 0, 1, "1 = jiggle rules on your own character (and your pet)", 0},
    {"who.group", 1, 0, 1, "1 = on your party and raid members (and their pets)", 0},
    {"who.players", 1, 0, 1, "1 = on other players", 0},
    {"who.npcs", 1, 0, 1, "1 = on NPCs and creatures", 0},
    {"profiles.raidGroups", 1, 0, 1, "1 = being in a raid group counts as Raid (not only raid and battleground instances)", 0},
    {"foliage.radius", 1.4, 0, 10, "yards: how close a character must be to push a plant", 0},
    {"foliage.push", 0.9, 0, 4, "how far plants bend away from a character (slope at the edge of the radius)", 0},
    {"foliage.stiffness", 2.2, 0.1, 20, "Hz: how fast a plant springs back", 0},
    {"foliage.damping", 0.18, 0, 2, "0..1+: low = plants wobble after being pushed, 1 = no wobble", 0},
    {"foliage.maxBend", 0.9, 0, 3, "largest slope a plant bends to (1 = 45 degrees)", 0},
    {"foliage.wind", 0.035, 0, 1, "extra wind sway (slope); 0 = none", 0},
    {"foliage.windSpeed", 1.3, 0, 10, "wind sway speed", 0},
    {"foliage.windDir", 45, 0, 360, "wind direction in degrees (0 = north)", 0},
    {"foliage.maxHeight", 4.5, 0, 50, "yards: only plants shorter than this bend from pushes (taller ones only sway)", 0},
    {"foliage.playerOnly", 0, 0, 1, "1 = only your own character pushes plants (0 = every character and creature nearby)", 0},
    {"grass.radius", 0.9, 0, 5, "yards: how close a character must be to push grass", 0},
    {"grass.push", 1.1, 0, 4, "how far grass bends away (slope right next to a character)", 0},
    {"grass.stiffness", 1.6, 0.1, 20, "Hz: how fast grass springs back", 0},
    {"grass.damping", 0.22, 0, 2, "0..1+: low = grass wobbles after being pushed, 1 = no wobble", 0},
    {"grass.maxBend", 1.4, 0, 4, "largest slope grass bends to (1 = 45 degrees)", 0},
    {"menu.minimap", 1, 0, 1, "1 = show the Physics button on the minimap", 0},
    {"menu.minimapAngle", 200, 0, 360, "where the minimap button sits (degrees)", 0},
    {"menu.advanced", 0, 0, 1, "1 = the menu opens in Advanced mode", 0},
    {"debug.grassXform", 8, 0, 15, "Gx transform stack holding a grass chunk's (camera-relative) world matrix", 0},
    {"debug.grassCamRel", 1, 0, 1, "1 = that matrix is relative to the camera", 0},
    {"debug.unitModelOffset", 0xD8, 0, 8192, "CGUnit_C offset of the unit's CM2Model pointer (found with Physics.FindModelOffset in dev builds); 0 = off", 0},
    {"debug.log", 0, 0, 1, "1 = write a full log to Physics.log (startup, profiles, every model seen for the first time); 0 = only problems", 0},
};

const char* kCatNames[kCategories] = {"chest", "belly", "hair", "ears", "tail", "cloth", "other"};

// Bouncy / Subtle per category (the Presets tab of the plan): stiffness, damping, maxOffset.
const float kBouncy[kCategories][3] = {
    {0.62f, 0.40f, 2.0f},   // chest: 4.2 -> 2.6 Hz, 0.2 -> 0.08, 0.045 -> 0.09 yd
    {0.62f, 0.40f, 2.0f},   // belly: like the chest
    {0.667f, 0.5f, 1.5f},   // hair: 1.8 -> 1.2 Hz, 0.3 -> 0.15, 0.8 -> 1.2 rad
    {0.686f, 0.48f, 1.6f},  // ears: 3.5 -> 2.4 Hz, 0.25 -> 0.12, 0.5 -> 0.8 rad
    {0.7f, 0.5f, 1.5f},     // tail: 2.0 -> 1.4 Hz, 0.3 -> 0.15, 0.8 -> 1.2 rad
    {0.72f, 0.571f, 1.5f},  // cloth: 2.5 -> 1.8 Hz, 0.35 -> 0.2, 0.6 -> 0.9 rad
    {0.7f, 0.5f, 1.5f},     // other
};
const float kBouncyBushPush = 1.556f, kBouncyBushDamping = 0.444f;    // 0.9 -> 1.4, 0.18 -> 0.08
const float kBouncyGrassPush = 1.455f, kBouncyGrassDamping = 0.455f;  // 1.1 -> 1.6, 0.22 -> 0.1

std::deque<std::string> g_names;  // storage for the generated key names
std::vector<Key> g_keys;

void buildKeys() {
  if (!g_keys.empty()) return;
  for (const Key& k : kBaseKeys) {
    g_keys.push_back(k);
    if (strcmp(k.name, "general.timeScale") != 0) continue;
    // the category keys follow [general]
    for (int c = 0; c < kCategories; ++c) {
      struct {
        const char* key;
        double def, min, max;
        const char* comment;
      } const ck[] = {
          {"enabled", 1, 0, 1, "1 = on"},
          {"strength", 1, 0, 3, "times every rule's strength (how far the bones move)"},
          {"stiffness", 1, 0.1, 5, "times every rule's stiffness (higher = faster, tighter)"},
          {"damping", 1, 0, 3, "times every rule's damping (lower = wobbles longer)"},
          {"maxOffset", 1, 0, 4, "times every rule's maxOffset (how far bones can go)"},
          {"who", 15, 0, 15, "whose models: 1 you, 2 your group, 4 other players, 8 NPCs; add them up (15 = all)"},
      };
      for (const auto& x : ck) {
        g_names.push_back(std::string("cat.") + kCatNames[c] + "." + x.key);
        g_keys.push_back(Key{g_names.back().c_str(), x.def, x.min, x.max, x.comment, x.def});
      }
    }
  }
}

const char* kDefaultMatch =
    "bush,shrub,fern,grass,plant,flower,reed,weed,kelp,seaweed,crop,wheat,corn,vine,cattail,lily,"
    "frond,thorn,bramble,cactus,mushroom,shroom,bulrush,pumpkin,cabbage,hay,leaf,ivy,sapling,heather,clover,"
    "coral,anemone,tallgrass,palmshort,smallpalm";
const char* kDefaultExclude = "tree,rock,boulder,stump,log,fence,building,wall,house,trunk,root";

std::string g_ini;

// Performance profiles: the keys a profile holds, and the built-in values.
const char* kProfileKeys[] = {"who.self", "who.group", "who.players", "who.npcs", "general.maxModels", "general.distance",
                              "foliage.playerOnly", "general.foliage", "general.grass"};
const char* kDefaultCities = "stormwind city,ironforge,darnassus,orgrimmar,thunder bluff,undercity,alah'thalas";
const char* kDefaultBattlegrounds = "warsong gulch,arathi basin,alterac valley";

std::vector<Preset> defaultProfiles() {
  auto mk = [](const char* name, std::vector<double> vals) {
    Preset p{name, {}};
    for (size_t i = 0; i < vals.size(); ++i) p.values.emplace_back(kProfileKeys[i], vals[i]);
    return p;
  };
  //                 self group players npcs maxModels distance playerOnly foliage grass
  return {mk("Raid", {1, 1, 0, 0, 10, 40, 1, 1, 1}),    // you and your group only, nearest 10, plants: only you push
          mk("Normal", {1, 1, 1, 1, 60, 60, 0, 1, 1}),  // the defaults
          mk("City", {1, 1, 1, 0, 15, 40, 1, 1, 1})};   // crowds: no NPCs, nearest 15
}

// Bumped when built-in rules are added; an ini with an older rulesVersion gets the missing ones appended once.
//   1 = SoftBody v0 (female rules), 2 = male rules, 3 = creatures
constexpr int kRulesVersion = 3;
int g_iniRulesVersion = 0;

Key* find(const char* name) {
  buildKeys();
  for (auto& k : g_keys)
    if (_stricmp(k.name, name) == 0) return &k;
  return nullptr;
}

double val(const char* name) {
  Key* k = find(name);
  return k ? k->value : 0;
}

std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::vector<std::string> splitList(const std::string& s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i <= s.size()) {
    size_t j = s.find(',', i);
    if (j == std::string::npos) j = s.size();
    std::string t = normPath(trim(s.substr(i, j - i)));
    if (!t.empty()) out.push_back(t);
    i = j + 1;
  }
  return out;
}


void refresh() {
  v.enabled = val("general.enabled") != 0;
  v.characters = val("general.characters") != 0;
  v.foliage = val("general.foliage") != 0;
  v.grass = val("general.grass") != 0;
  v.grassRadius = val("grass.radius");
  v.grassXform = (int)val("debug.grassXform");
  v.grassCamRel = val("debug.grassCamRel") != 0;
  v.grassPush = val("grass.push");
  v.grassStiffness = val("grass.stiffness");
  v.grassDamping = val("grass.damping");
  v.grassMaxBend = val("grass.maxBend");
  v.distance = val("general.distance");
  v.timeScale = val("general.timeScale");
  v.folRadius = val("foliage.radius");
  v.folPush = val("foliage.push");
  v.folStiffness = val("foliage.stiffness");
  v.folDamping = val("foliage.damping");
  v.folMaxBend = val("foliage.maxBend");
  v.folWind = val("foliage.wind");
  v.folWindSpeed = val("foliage.windSpeed");
  v.folWindDir = val("foliage.windDir");
  v.folMaxHeight = val("foliage.maxHeight");
  v.folPlayerOnly = val("foliage.playerOnly") != 0;
  v.debugLog = val("debug.log") != 0;
  logVerbose(v.debugLog);
  v.bounce = val("general.bounce");
  v.maxModels = (int)val("general.maxModels");
  v.sizes = val("general.sizes") != 0;
  v.detail = val("general.detail") != 0;
  v.unitModelOffset = val("debug.unitModelOffset");
  int who = (val("who.self") != 0 ? 1 : 0) | (val("who.group") != 0 ? 2 : 0) | (val("who.players") != 0 ? 4 : 0) |
            (val("who.npcs") != 0 ? 8 : 0);
  for (int c = 0; c < kCategories; ++c)
    v.whoMask[c] = who & (int)val((std::string("cat.") + kCatNames[c] + ".who").c_str());
  auto toward = [](float ratio) { return std::max(0.02f, 1.0f + (ratio - 1.0f) * (float)v.bounce); };
  v.folPush *= toward(kBouncyBushPush);
  v.folDamping *= toward(kBouncyBushDamping);
  v.grassPush *= toward(kBouncyGrassPush);
  v.grassDamping *= toward(kBouncyGrassDamping);
  for (Rule& r : v.rules) {
    int c = r.category >= 0 && r.category < kCategories ? r.category : Other;
    std::string p = std::string("cat.") + kCatNames[c] + ".";
    r.effOn = r.enabled && val((p + "enabled").c_str()) != 0;
    r.effStiffness = std::max(0.1f, r.stiffness * (float)val((p + "stiffness").c_str()) * toward(kBouncy[c][0]));
    r.effDamping = std::max(0.0f, r.damping * (float)val((p + "damping").c_str()) * toward(kBouncy[c][1]));
    r.effMaxOffset = std::max(0.0f, r.maxOffset * (float)val((p + "maxOffset").c_str()) * toward(kBouncy[c][2]));
    r.effStrength = r.strength * (float)val((p + "strength").c_str());
  }
  InterlockedIncrement(&generation);
}

// Built-in jiggle rules. Bone numbers come from Physics.Dump() on the 1.12 character models.
Rule makeRule(const char* name, const char* model, std::vector<int> bones, Mode mode, float hz, float zeta, float maxOff) {
  Rule r;
  r.name = name;
  r.category = guessCategory(name);
  r.models = splitList(model);
  r.bones = std::move(bones);
  r.mode = mode;
  r.stiffness = hz;
  r.damping = zeta;
  r.maxOffset = maxOff;
  return r;
}

Rule off(Rule r) {  // shipped turned off: the user turns it on in the menu
  r.enabled = false;
  return r;
}

std::vector<Rule> defaultRules() {
  std::vector<Rule> r;
  // Turtle's goblin female (156 bones): 13/15 chest (children of the upper spine, in front, left/right),
  // 37-53-66-79 the hair chain off the back of the head, 38/39/43/44 and their children the ears.
  r.push_back(makeRule("GoblinFemaleChest", "character\\goblin\\female\\", {13, 15}, Mode::Spring, 4.5f, 0.22f, 0.05f));
  r.push_back(makeRule("GoblinFemaleHair", "character\\goblin\\female\\", {37, 53, 66, 79}, Mode::Chain, 2.2f, 0.3f, 0.7f));
  r.push_back(makeRule("GoblinFemaleEars", "character\\goblin\\female\\", {38, 54, 39, 55, 68, 43, 56, 44, 57, 70},
                       Mode::Chain, 3.5f, 0.25f, 0.5f));
  // Turtle's human female (122 bones): 9/10 chest (children of the upper spine 4, in front), 31-37-42-47 the
  // ponytail chain, 7-14 / 8-15 the back and front flaps below the belt.
  r.push_back(makeRule("HumanFemaleChest", "character\\human\\female\\", {9, 10}, Mode::Spring, 4.2f, 0.2f, 0.045f));
  r.push_back(makeRule("HumanFemaleHair", "character\\human\\female\\", {31, 37, 42, 47}, Mode::Chain, 1.8f, 0.3f, 0.8f));
  r.push_back(makeRule("HumanFemaleFlaps", "character\\human\\female\\", {7, 14, 8, 15}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  // Other female races (bone numbers from Physics.Dump of the 1.18.1 models; high elf = bloodelf, undead = scourge).
  // Checked against skin weights (Physics.Dump): dwarf has one bust bone, gnome's chest bones carry no
  // vertices, and gnome, undead and troll hair is rigid on the head bone.
  r.push_back(makeRule("NightElfFemaleChest", "character\\nightelf\\female\\", {9, 10}, Mode::Spring, 4.2f, 0.2f, 0.05f));
  r.push_back(makeRule("NightElfFemaleHair", "character\\nightelf\\female\\", {35, 43, 48}, Mode::Chain, 1.8f, 0.3f, 0.8f));
  r.push_back(makeRule("NightElfFemaleFlaps", "character\\nightelf\\female\\", {5, 14, 6, 15, 22}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(makeRule("DwarfFemaleChest", "character\\dwarf\\female\\", {9}, Mode::Spring, 4.5f, 0.22f, 0.04f));  // one bone for the whole bust
  r.push_back(makeRule("DwarfFemaleBraids", "character\\dwarf\\female\\", {29, 38, 45, 58, 39, 46, 59, 30, 40, 47, 60}, Mode::Chain, 2.0f, 0.3f, 0.7f));
  r.push_back(makeRule("DwarfFemaleFlaps", "character\\dwarf\\female\\", {8, 14, 24, 7, 13}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(makeRule("GnomeFemaleFlaps", "character\\gnome\\female\\", {7, 14, 8, 15}, Mode::Chain, 3.0f, 0.35f, 0.6f));
  r.push_back(makeRule("HighElfFemaleChest", "character\\bloodelf\\female\\", {20, 21}, Mode::Spring, 4.2f, 0.2f, 0.045f));
  r.push_back(makeRule("HighElfFemaleHair", "character\\bloodelf\\female\\", {38, 50, 65}, Mode::Chain, 1.8f, 0.3f, 0.8f));
  r.push_back(makeRule("HighElfFemaleEars", "character\\bloodelf\\female\\", {39, 51, 44, 57}, Mode::Chain, 3.5f, 0.25f, 0.4f));
  r.push_back(makeRule("HighElfFemaleFlaps", "character\\bloodelf\\female\\", {8, 16, 25, 7, 15, 9, 17, 26}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(makeRule("OrcFemaleChest", "character\\orc\\female\\", {9, 10}, Mode::Spring, 4.2f, 0.2f, 0.05f));
  r.push_back(makeRule("OrcFemaleHair", "character\\orc\\female\\", {32, 39, 45, 51, 34, 40, 46, 52}, Mode::Chain, 1.8f, 0.3f, 0.8f));
  r.push_back(makeRule("OrcFemaleFlaps", "character\\orc\\female\\", {8, 17, 27, 7, 16}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(makeRule("UndeadFemaleChest", "character\\scourge\\female\\", {9, 10}, Mode::Spring, 4.5f, 0.22f, 0.04f));
  r.push_back(makeRule("UndeadFemaleFlaps", "character\\scourge\\female\\", {7, 18, 25, 8, 19, 26}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(makeRule("TaurenFemaleChest", "character\\tauren\\female\\", {11, 12}, Mode::Spring, 3.8f, 0.2f, 0.06f));
  r.push_back(makeRule("TaurenFemaleTail", "character\\tauren\\female\\", {9, 18, 30, 46}, Mode::Chain, 2.0f, 0.3f, 0.8f));
  r.push_back(makeRule("TaurenFemaleBraids", "character\\tauren\\female\\", {22, 40, 47, 54, 23, 41, 48, 55}, Mode::Chain, 2.2f, 0.3f, 0.6f));
  r.push_back(makeRule("TaurenFemaleEars", "character\\tauren\\female\\", {35, 36}, Mode::Chain, 3.5f, 0.25f, 0.5f));
  r.push_back(makeRule("TaurenFemaleFlaps", "character\\tauren\\female\\", {7, 16, 28, 8, 17, 29}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(makeRule("TrollFemaleChest", "character\\troll\\female\\", {12, 13}, Mode::Spring, 4.2f, 0.2f, 0.05f));
  r.push_back(makeRule("TrollFemaleFlaps", "character\\troll\\female\\", {5, 14, 21, 6, 15, 22}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  // Male models (1.18.1; bones checked against skin weights). Belly and chest ship turned off. No male model has a
  // belly bone: the belly rules spring the lower-spine bone on its own (children off), which moves the midsection.
  // Beards only where a bone carries them (dwarf, gnome, orc); other beards are skinned to the jaw or head.
  auto belly = [](const char* name, const char* model, int bone) {
    Rule r = makeRule(name, model, {bone}, Mode::Spring, 4.0f, 0.25f, 0.025f);
    r.children = false;
    r.enabled = false;
    return r;
  };
  r.push_back(belly("HumanMaleBelly", "character\\human\\male\\", 2));
  r.push_back(makeRule("HumanMaleHair", "character\\human\\male\\", {28, 34, 39, 50, 61}, Mode::Chain, 1.8f, 0.3f, 0.8f));
  r.push_back(makeRule("HumanMaleFlaps", "character\\human\\male\\", {5, 12, 6, 13, 19}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(off(makeRule("DwarfMaleChest", "character\\dwarf\\male\\", {9, 10}, Mode::Spring, 4.5f, 0.25f, 0.03f)));
  r.push_back(belly("DwarfMaleBelly", "character\\dwarf\\male\\", 2));
  r.push_back(makeRule("DwarfMaleHair", "character\\dwarf\\male\\", {32, 41, 46, 33, 42, 47}, Mode::Chain, 2.0f, 0.3f, 0.7f));
  r.push_back(makeRule("DwarfMaleBeard", "character\\dwarf\\male\\", {34}, Mode::Chain, 2.2f, 0.35f, 0.35f));
  r.push_back(makeRule("DwarfMaleFlaps", "character\\dwarf\\male\\", {5, 14, 6, 15, 21}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(belly("GnomeMaleBelly", "character\\gnome\\male\\", 2));
  r.push_back(makeRule("GnomeMaleBeard", "character\\gnome\\male\\", {29}, Mode::Chain, 2.4f, 0.35f, 0.35f));
  r.push_back(makeRule("GnomeMaleFlaps", "character\\gnome\\male\\", {7, 16, 8, 17}, Mode::Chain, 3.0f, 0.35f, 0.6f));
  r.push_back(belly("NightElfMaleBelly", "character\\nightelf\\male\\", 2));
  r.push_back(makeRule("NightElfMaleHair", "character\\nightelf\\male\\", {30, 39, 49}, Mode::Chain, 1.8f, 0.3f, 0.8f));
  r.push_back(makeRule("NightElfMaleEars", "character\\nightelf\\male\\", {27, 37, 28, 38}, Mode::Chain, 3.5f, 0.25f, 0.4f));
  r.push_back(makeRule("NightElfMaleFlaps", "character\\nightelf\\male\\", {5, 14, 6, 15, 21}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(belly("HighElfMaleBelly", "character\\bloodelf\\male\\", 1));
  r.push_back(makeRule("HighElfMaleHair", "character\\bloodelf\\male\\", {46}, Mode::Chain, 1.8f, 0.3f, 0.8f));
  r.push_back(makeRule("HighElfMaleEars", "character\\bloodelf\\male\\", {47, 52, 50, 51}, Mode::Chain, 3.5f, 0.25f, 0.4f));
  r.push_back(makeRule("HighElfMaleFlaps", "character\\bloodelf\\male\\", {5, 12, 25, 8, 16, 27, 6, 13}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(off(makeRule("OrcMaleChest", "character\\orc\\male\\", {9, 10}, Mode::Spring, 4.5f, 0.25f, 0.03f)));
  r.push_back(belly("OrcMaleBelly", "character\\orc\\male\\", 2));
  r.push_back(makeRule("OrcMaleHair", "character\\orc\\male\\", {31, 40, 46, 52, 32, 41, 47, 53}, Mode::Chain, 1.8f, 0.3f, 0.8f));
  r.push_back(makeRule("OrcMaleBeard", "character\\orc\\male\\", {33}, Mode::Chain, 2.4f, 0.35f, 0.3f));
  r.push_back(makeRule("OrcMaleFlaps", "character\\orc\\male\\", {5, 14, 6, 15, 21}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(belly("UndeadMaleBelly", "character\\scourge\\male\\", 2));
  r.push_back(makeRule("UndeadMaleFlaps", "character\\scourge\\male\\", {7, 16, 25, 8, 17, 26}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(belly("TaurenMaleBelly", "character\\tauren\\male\\", 2));
  r.push_back(makeRule("TaurenMaleTail", "character\\tauren\\male\\", {7, 15, 27, 47}, Mode::Chain, 2.0f, 0.3f, 0.8f));
  r.push_back(makeRule("TaurenMaleBraids", "character\\tauren\\male\\", {21, 41, 49, 22, 42, 50}, Mode::Chain, 2.2f, 0.3f, 0.6f));
  r.push_back(makeRule("TaurenMaleBeard", "character\\tauren\\male\\", {38, 48, 53, 60}, Mode::Chain, 2.2f, 0.3f, 0.5f));
  r.push_back(makeRule("TaurenMaleEars", "character\\tauren\\male\\", {34, 35}, Mode::Chain, 3.5f, 0.25f, 0.5f));
  r.push_back(makeRule("TaurenMaleFlaps", "character\\tauren\\male\\", {8, 16, 28, 9, 17}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(off(makeRule("TrollMaleChest", "character\\troll\\male\\", {15, 16}, Mode::Spring, 4.5f, 0.25f, 0.03f)));
  r.push_back(belly("TrollMaleBelly", "character\\troll\\male\\", 3));
  r.push_back(makeRule("TrollMaleHair", "character\\troll\\male\\", {39}, Mode::Chain, 2.2f, 0.3f, 0.5f));
  r.push_back(makeRule("TrollMaleEars", "character\\troll\\male\\", {36, 44, 38, 45}, Mode::Chain, 3.5f, 0.25f, 0.4f));
  r.push_back(makeRule("TrollMaleFlaps", "character\\troll\\male\\", {5, 10, 20, 7, 12}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  r.push_back(belly("GoblinMaleBelly", "character\\goblin\\male\\", 2));
  r.push_back(makeRule("GoblinMaleHair", "character\\goblin\\male\\", {34, 47, 52, 63, 72}, Mode::Chain, 2.2f, 0.3f, 0.7f));
  r.push_back(makeRule("GoblinMaleEars", "character\\goblin\\male\\", {35, 48, 53, 39, 49, 54}, Mode::Chain, 3.5f, 0.25f, 0.5f));
  r.push_back(makeRule("GoblinMaleFlaps", "character\\goblin\\male\\", {5, 14, 23, 8, 17, 26}, Mode::Chain, 2.5f, 0.35f, 0.6f));
  // Creatures (1.18.1 models, reached with display morphs). Tails, ears and feathers only.
  auto weighted = [](Rule r, std::vector<float> w) {
    r.boneWeights = std::move(w);
    return r;
  };
  r.push_back(makeRule("CatTail", "creature\\tiger\\", {43, 49, 54, 59}, Mode::Chain, 2.0f, 0.3f, 0.6f));  // panthers, lions, tigers
  r.push_back(makeRule("CatEars", "creature\\tiger\\", {31, 32}, Mode::Chain, 4.0f, 0.3f, 0.3f));
  {
    // the wolf's tail segments are siblings under the pelvis: swing them about the tail base (42), more at the tip
    Rule w = weighted(makeRule("WolfTail", "creature\\wolf\\", {41, 40, 39, 38}, Mode::Chain, 2.0f, 0.3f, 0.5f), {0.6f, 0.8f, 1.0f, 1.15f});
    w.root = 42;
    w.children = false;
    r.push_back(w);
  }
  r.push_back(makeRule("WolfEars", "creature\\wolf\\", {45, 46}, Mode::Chain, 4.0f, 0.3f, 0.3f));
  r.push_back(makeRule("HorseTail", "creature\\horse\\", {30, 41, 48, 57}, Mode::Chain, 1.8f, 0.3f, 0.6f));
  r.push_back(makeRule("HorseEars", "creature\\horse\\", {52, 53}, Mode::Chain, 4.0f, 0.3f, 0.3f));
  r.push_back(makeRule("KodoTail", "creature\\kodobeast\\", {41, 44}, Mode::Chain, 1.6f, 0.3f, 0.5f));
  r.push_back(makeRule("RaptorTail", "creature\\raptor\\", {16, 28, 36, 43}, Mode::Chain, 2.0f, 0.3f, 0.4f));
  r.push_back(makeRule("PlainstriderTail", "creature\\tallstrider\\", {7, 8, 9}, Mode::Chain, 3.0f, 0.3f, 0.5f));
  r.push_back(makeRule("PlainstriderWings", "creature\\tallstrider\\", {17, 22, 18, 23}, Mode::Chain, 3.0f, 0.3f, 0.4f));
  r.push_back(makeRule("PlainstriderCrest", "creature\\tallstrider\\", {27}, Mode::Chain, 3.5f, 0.3f, 0.4f));
  // Illusion: toy models (and the NPCs that use them). Recolors share a model, so one rule covers them all: the
  // six dryads, the four wardens (keeper of the grove), worgen and worgen mage.
  auto rootTail = [&](const char* name, const char* model, int root, std::vector<int> bones) {
    std::vector<float> w;
    for (size_t i = 0; i < bones.size(); ++i) w.push_back(0.4f + 0.8f * (float)i / (float)std::max<size_t>(1, bones.size() - 1));
    Rule t = weighted(makeRule(name, model, std::move(bones), Mode::Chain, 1.8f, 0.3f, 0.35f), w);
    t.root = root;
    t.children = false;
    return t;
  };
  r.push_back(makeRule("SuccubusTail", "creature\\succubus\\", {16, 25, 33, 48, 60}, Mode::Chain, 2.0f, 0.3f, 0.6f));
  r.push_back(makeRule("SuccubusHair", "creature\\succubus\\", {50, 63, 89}, Mode::Chain, 1.8f, 0.3f, 0.7f));
  r.push_back(off(makeRule("SuccubusWings", "creature\\succubus\\", {31, 46, 58, 83, 32, 47, 59, 84}, Mode::Chain, 2.5f, 0.35f, 0.3f)));
  r.push_back(makeRule("IncubusTail", "creature\\incubus_low\\", {11, 18, 30, 40, 51, 60}, Mode::Chain, 2.0f, 0.3f, 0.5f));
  r.push_back(rootTail("SirenTail", "creature\\nagafemale\\", 23, {24, 25, 26, 27, 28, 29, 30, 31}));
  r.push_back(rootTail("NagaMaleTail", "creature\\nagamale\\", 24, {25, 26, 27, 28, 29, 30, 31, 32}));
  r.push_back(makeRule("NagaMaleTendrilHair", "creature\\nagamale\\",
                       {50, 62, 51, 63, 52, 64, 77, 81, 53, 65, 78, 82, 54, 66, 79, 83, 55, 67, 80, 84}, Mode::Chain, 2.0f, 0.3f, 0.6f));
  r.push_back(rootTail("FlamewakerTail", "creature\\salamander\\", 21, {22, 23, 24, 25, 26, 27, 28, 29}));
  r.push_back(makeRule("FlamewakerTendrilHair", "creature\\salamander\\",
                       {44, 55, 69, 73, 45, 56, 70, 74, 46, 57, 71, 75, 54, 68, 72}, Mode::Chain, 2.0f, 0.3f, 0.6f));
  r.push_back(makeRule("DryadTail", "creature\\dryad\\", {25, 31, 46}, Mode::Chain, 3.0f, 0.3f, 0.5f));
  r.push_back(makeRule("DryadHair", "creature\\dryad\\", {48, 67, 49, 68}, Mode::Chain, 1.8f, 0.3f, 0.6f));
  r.push_back(makeRule("KeeperTail", "creature\\keeperofthegrove\\", {37, 47}, Mode::Chain, 2.5f, 0.3f, 0.5f));
  r.push_back(makeRule("KeeperHair", "creature\\keeperofthegrove\\", {59, 69}, Mode::Chain, 1.8f, 0.3f, 0.6f));
  r.push_back(makeRule("HarpyTail", "creature\\harpy\\", {17, 26}, Mode::Chain, 3.0f, 0.3f, 0.5f));
  r.push_back(makeRule("HarpyHair", "creature\\harpy\\", {53, 63, 68, 54, 64, 55, 65}, Mode::Chain, 1.8f, 0.3f, 0.7f));
  r.push_back(makeRule("SatyrTail", "creature\\satyr\\", {22, 29, 38, 46, 61, 71, 73}, Mode::Chain, 2.0f, 0.3f, 0.4f));
  r.push_back(makeRule("SatyrHair", "creature\\satyr\\", {42, 59, 69}, Mode::Chain, 1.8f, 0.3f, 0.6f));
  r.push_back(makeRule("WorgenTail", "creature\\worgen\\,creature\\worgenmage\\", {8}, Mode::Chain, 2.5f, 0.3f, 0.6f));
  r.push_back(makeRule("WorgenManeHair", "creature\\worgen\\,creature\\worgenmage\\", {9}, Mode::Chain, 3.0f, 0.35f, 0.3f));
  r.push_back(makeRule("GnollTail", "creature\\gnoll\\", {9, 16, 24}, Mode::Chain, 2.5f, 0.3f, 0.5f));
  return r;
}

std::vector<int> intList(const std::string& value) {
  std::vector<int> out;
  for (const std::string& t : splitList(value))
    if (!t.empty() && isdigit((unsigned char)t[0])) out.push_back(atoi(t.c_str()));
  return out;
}

void setDetailKey(DetailRule& r, const std::string& key, const std::string& value) {
  std::string k = key;
  std::transform(k.begin(), k.end(), k.begin(), ::tolower);
  double f = atof(value.c_str());
  if (k == "model" || k == "models") {
    r.models = splitList(value);
  } else if (k == "bones") {
    r.bones = intList(value);
  } else if (k == "geosets") {
    r.geosets = intList(value);
  } else if (k == "level") {
    r.level = std::min(2, std::max(0, (int)f));
  } else if (k == "smooth") {
    r.smooth = f != 0;
  } else if (k == "children") {
    r.children = f != 0;
  } else if (k == "enabled") {
    r.enabled = f != 0;
  }
}

float clampSize(float f) { return std::min(2.0f, std::max(0.5f, f)); }

void setScaleKey(ScaleRule& r, const std::string& key, const std::string& value) {
  std::string k = key;
  std::transform(k.begin(), k.end(), k.begin(), ::tolower);
  if (k == "model" || k == "models") {
    r.models = splitList(value);
  } else if (k == "bones") {
    r.bones.clear();
    r.factors.clear();
    for (const std::string& t : splitList(value)) {
      if (t.empty() || !isdigit((unsigned char)t[0])) continue;
      Scale3 f;
      size_t c = t.find(':');
      if (c != std::string::npos) {
        float a = 1, b = 1, d = 1;
        int n = sscanf(t.c_str() + c + 1, "%fx%fx%f", &a, &b, &d);
        if (n == 1) b = d = a;
        if (n == 2) d = 1;
        f.x = clampSize(a), f.y = clampSize(b), f.z = clampSize(d);
      }
      int bone = atoi(t.c_str());
      bool dup = false;
      for (size_t i = 0; i < r.bones.size(); ++i)
        if (r.bones[i] == bone) r.factors[i] = f, dup = true;
      if (!dup) r.bones.push_back(bone), r.factors.push_back(f);
    }
  } else if (k == "category") {
    int c = categoryFromName(trim(value));
    r.category = c >= 0 ? c : Other;
  } else if (k == "children") {
    r.children = atof(value.c_str()) != 0;
  } else if (k == "enabled") {
    r.enabled = atof(value.c_str()) != 0;
  }
}

void setRuleKey(Rule& r, const std::string& key, const std::string& value) {
  std::string k = key;
  std::transform(k.begin(), k.end(), k.begin(), ::tolower);
  float f = (float)atof(value.c_str());
  if (k == "model" || k == "models") {
    r.models = splitList(value);
  } else if (k == "bones") {
    r.bones.clear();
    r.keyBones.clear();
    r.boneWeights.clear();
    r.keyWeights.clear();
    for (const std::string& t : splitList(value)) {
      // "9", "9:0.5", "key3", "key3:0.5"
      bool key = t.rfind("key", 0) == 0;
      std::string rest = key ? t.substr(3) : t;
      if (key && !rest.empty() && (rest[0] == ':' || rest[0] == '=')) rest = rest.substr(1);
      if (rest.empty() || !isdigit((unsigned char)rest[0])) continue;
      size_t c = rest.find(':');
      float w = c == std::string::npos ? 1.0f : std::max(0.0f, (float)atof(rest.c_str() + c + 1));
      (key ? r.keyBones : r.bones).push_back(atoi(rest.c_str()));
      (key ? r.keyWeights : r.boneWeights).push_back(w);
    }
  } else if (k == "category") {
    int c = categoryFromName(trim(value));
    r.category = c >= 0 ? c : Other;
  } else if (k == "mode") {
    r.mode = _stricmp(trim(value).c_str(), "chain") == 0 ? Mode::Chain : Mode::Spring;
  } else if (k == "stiffness") {
    r.stiffness = std::max(0.1f, f);
  } else if (k == "damping") {
    r.damping = std::max(0.0f, f);
  } else if (k == "strength") {
    r.strength = f;
  } else if (k == "maxoffset") {
    r.maxOffset = std::max(0.0f, f);
  } else if (k == "gravity") {
    r.gravity = f;
  } else if (k == "root") {
    r.root = trim(value).empty() ? -1 : atoi(value.c_str());
  } else if (k == "children") {
    r.children = f != 0;
  } else if (k == "enabled") {
    r.enabled = f != 0;
  }
}

}  // namespace

std::string joinList(const std::vector<std::string>& l) {
  std::string s;
  for (size_t i = 0; i < l.size(); ++i) s += (i ? "," : "") + l[i];
  return s;
}

std::string scaleBones(const ScaleRule& r) {
  std::string s;
  char b[64];
  for (size_t i = 0; i < r.bones.size(); ++i) {
    const Scale3& f = r.factors[i];
    if (f.x == f.y && f.y == f.z)
      snprintf(b, sizeof b, "%s%d:%g", i ? "," : "", r.bones[i], f.x);
    else
      snprintf(b, sizeof b, "%s%d:%gx%gx%g", i ? "," : "", r.bones[i], f.x, f.y, f.z);
    s += b;
  }
  return s;
}

bool setScale(int i, const std::string& key, const std::string& value) {
  if (i < 0 || i >= (int)v.scales.size()) return false;
  if (_stricmp(key.c_str(), "name") == 0) {
    if (trim(value).empty()) return false;
    v.scales[i].name = trim(value);
  } else {
    setScaleKey(v.scales[i], key, value);
  }
  refresh();
  return true;
}

std::string joinInts(const std::vector<int>& l) {
  std::string s;
  for (size_t i = 0; i < l.size(); ++i) s += (i ? "," : "") + std::to_string(l[i]);
  return s;
}

bool setDetail(int i, const std::string& key, const std::string& value) {
  if (i < 0 || i >= (int)v.details.size()) return false;
  if (_stricmp(key.c_str(), "name") == 0) {
    if (trim(value).empty()) return false;
    v.details[i].name = trim(value);
  } else {
    setDetailKey(v.details[i], key, value);
  }
  refresh();
  return true;
}

int addDetail(const std::string& name, const std::string& models) {
  DetailRule r;
  r.name = trim(name).empty() ? "Detail" : trim(name);
  r.models = splitList(models);
  v.details.push_back(r);
  refresh();
  return (int)v.details.size() - 1;
}

bool deleteDetail(int i) {
  if (i < 0 || i >= (int)v.details.size()) return false;
  v.details.erase(v.details.begin() + i);
  refresh();
  return true;
}

int addScale(const std::string& name, const std::string& models) {
  ScaleRule r;
  r.name = trim(name).empty() ? "Sizes" : trim(name);
  r.models = splitList(models);
  r.category = guessCategory(r.name);
  v.scales.push_back(r);
  refresh();
  return (int)v.scales.size() - 1;
}

bool deleteScale(int i) {
  if (i < 0 || i >= (int)v.scales.size()) return false;
  v.scales.erase(v.scales.begin() + i);
  refresh();
  return true;
}

float boneSize(const std::string& path, int bone, float factor) {
  std::string p = normPath(path);
  size_t slash = p.rfind('\\');
  std::string dir = slash == std::string::npos ? p : p.substr(0, slash + 1);
  std::string file = slash == std::string::npos ? p : p.substr(slash + 1);
  size_t dot = file.rfind('.');
  if (dot != std::string::npos) file = file.substr(0, dot);
  std::string name = "Sizes " + file;
  int idx = -1;
  for (size_t i = 0; i < v.scales.size(); ++i)
    if (_stricmp(v.scales[i].name.c_str(), name.c_str()) == 0) idx = (int)i;
  if (factor < 0) {  // read: any enabled rule for this model
    for (const ScaleRule& r : v.scales) {
      bool match = false;
      for (const auto& m : r.models) match |= m == "*" || p.find(m) != std::string::npos;
      if (!match || !r.enabled) continue;
      for (size_t i = 0; i < r.bones.size(); ++i)
        if (r.bones[i] == bone) return r.factors[i].x;
    }
    return 1.0f;
  }
  if (idx < 0) {
    if (std::fabs(factor - 1.0f) < 0.001f) return 1.0f;
    idx = addScale(name, dir);
  }
  ScaleRule& r = v.scales[idx];
  float f = clampSize(factor);
  bool found = false;
  for (size_t i = 0; i < r.bones.size(); ++i)
    if (r.bones[i] == bone) {
      found = true;
      if (std::fabs(f - 1.0f) < 0.001f) {
        r.bones.erase(r.bones.begin() + i);
        r.factors.erase(r.factors.begin() + i);
      } else {
        r.factors[i] = Scale3{f, f, f};
      }
      break;
    }
  if (!found && std::fabs(f - 1.0f) >= 0.001f) r.bones.push_back(bone), r.factors.push_back(Scale3{f, f, f});
  refresh();
  return std::fabs(f - 1.0f) < 0.001f ? 1.0f : f;
}

std::string ruleBones(const Rule& r) {
  std::string s;
  char b[48];
  auto add = [&](const char* pre, int i, float w) {
    if (w == 1.0f)
      snprintf(b, sizeof b, "%s%s%d", s.empty() ? "" : ",", pre, i);
    else
      snprintf(b, sizeof b, "%s%s%d:%g", s.empty() ? "" : ",", pre, i, w);
    s += b;
  };
  for (size_t i = 0; i < r.bones.size(); ++i) add("", r.bones[i], i < r.boneWeights.size() ? r.boneWeights[i] : 1.0f);
  for (size_t i = 0; i < r.keyBones.size(); ++i) add("key", r.keyBones[i], i < r.keyWeights.size() ? r.keyWeights[i] : 1.0f);
  return s;
}

const char* categoryName(int c) { return c >= 0 && c < kCategories ? kCatNames[c] : "other"; }

int categoryFromName(const std::string& s) {
  for (int c = 0; c < kCategories; ++c)
    if (_stricmp(s.c_str(), kCatNames[c]) == 0) return c;
  return -1;
}

int guessCategory(const std::string& ruleName) {
  std::string n = ruleName;
  std::transform(n.begin(), n.end(), n.begin(), ::tolower);
  auto has = [&](std::initializer_list<const char*> l) {
    for (const char* w : l)
      if (n.find(w) != std::string::npos) return true;
    return false;
  };
  if (has({"belly", "gut", "tummy"})) return Belly;
  if (has({"chest", "breast", "bust", "pec"})) return Chest;
  if (has({"hair", "braid", "ponytail", "beard", "mane"})) return Hair;  // before tail and ears
  if (has({"ear", "crest"})) return Ears;
  if (has({"tail"})) return Tail;
  if (has({"flap", "cloth", "skirt", "cape", "robe", "loin"})) return Cloth;
  return Other;
}

std::string normPath(const std::string& s) {
  std::string o = s;
  for (char& c : o) c = c == '/' ? '\\' : (char)tolower((unsigned char)c);
  return o;
}

const std::string& iniPath() {
  if (g_ini.empty()) g_ini = gameDir() + "Physics.ini";
  return g_ini;
}

void resetDefaults() {
  buildKeys();
  for (auto& k : g_keys) k.value = k.def;
  v.preset = "Subtle";
  v.folMatch = splitList(kDefaultMatch);
  v.folExclude = splitList(kDefaultExclude);
  v.profiles = defaultProfiles();
  v.profileMode = "Auto";
  v.activeProfile.clear();
  v.cities = splitList(kDefaultCities);
  v.battlegrounds = splitList(kDefaultBattlegrounds);
  v.rules = defaultRules();
  v.scales.clear();
  v.details.clear();
  refresh();
}

namespace {
// Reads an ini over the current values. False if the file can't be opened.
bool parse(const std::string& path) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  std::vector<Rule> rules;
  bool sawRules = false;
  std::vector<ScaleRule> scales;
  ScaleRule* curScale = nullptr;
  std::vector<DetailRule> details;
  DetailRule* curDetail = nullptr;
  std::vector<Preset> presets;
  bool sawPresets = false;
  std::vector<Preset> profiles = defaultProfiles();
  g_iniRulesVersion = 1;
  std::string section;
  Rule* cur = nullptr;
  Preset* curPreset = nullptr;
  char line[2048];
  while (fgets(line, sizeof line, f)) {
    std::string s = trim(line);
    if (s.empty() || s[0] == ';' || s[0] == '#') continue;
    if (s[0] == '[') {
      size_t e = s.find(']');
      section = trim(s.substr(1, e == std::string::npos ? std::string::npos : e - 1));
      cur = nullptr;
      curPreset = nullptr;
      curScale = nullptr;
      curDetail = nullptr;
      std::string low = section;
      std::transform(low.begin(), low.end(), low.begin(), ::tolower);
      size_t c = section.find_first_of(":. ");
      std::string name = c == std::string::npos ? section : trim(section.substr(c + 1));
      if (low.rfind("detail:", 0) == 0) {
        details.emplace_back();
        curDetail = &details.back();
        curDetail->name = name;
      } else if (low.rfind("scale", 0) == 0) {
        scales.emplace_back();
        curScale = &scales.back();
        curScale->name = name;
      } else if (low.rfind("jiggle", 0) == 0) {
        sawRules = true;
        rules.emplace_back();
        cur = &rules.back();
        cur->name = name;
        cur->category = -1;  // guessed from the name unless the section says
      } else if (low.rfind("profile:", 0) == 0) {
        curPreset = nullptr;
        for (Preset& pr : profiles)
          if (_stricmp(pr.name.c_str(), name.c_str()) == 0) curPreset = &pr;
        if (!curPreset) profiles.push_back(Preset{name, {}}), curPreset = &profiles.back();
        curPreset->values.clear();
      } else if (low.rfind("preset", 0) == 0) {
        sawPresets = true;
        presets.emplace_back();
        curPreset = &presets.back();
        curPreset->name = name;
      }
      continue;
    }
    size_t eq = s.find('=');
    if (eq == std::string::npos) continue;
    std::string key = trim(s.substr(0, eq)), value = trim(s.substr(eq + 1));
    size_t sc = value.find(" ;");
    if (sc != std::string::npos) value = trim(value.substr(0, sc));
    if (cur) {
      setRuleKey(*cur, key, value);
      continue;
    }
    if (curDetail) {
      setDetailKey(*curDetail, key, value);
      continue;
    }
    if (curScale) {
      setScaleKey(*curScale, key, value);
      continue;
    }
    if (curPreset) {
      if (find(key.c_str())) curPreset->values.emplace_back(key, atof(value.c_str()));
      continue;
    }
    std::string full = section + "." + key;
    if (_stricmp(full.c_str(), "general.preset") == 0) {
      v.preset = value;
    } else if (_stricmp(full.c_str(), "general.profile") == 0) {
      v.profileMode = value.empty() ? "Auto" : value;
    } else if (_stricmp(full.c_str(), "profiles.cities") == 0) {
      v.cities = splitList(value);
    } else if (_stricmp(full.c_str(), "profiles.battlegrounds") == 0) {
      v.battlegrounds = splitList(value);
    } else if (_stricmp(full.c_str(), "general.rulesVersion") == 0) {
      g_iniRulesVersion = atoi(value.c_str());
    } else if (_stricmp(full.c_str(), "foliage.match") == 0) {
      v.folMatch = splitList(value);
    } else if (_stricmp(full.c_str(), "foliage.exclude") == 0) {
      v.folExclude = splitList(value);
    } else if (Key* k = find(full.c_str())) {
      k->value = std::min(std::max(atof(value.c_str()), k->min), k->max);
    }
  }
  fclose(f);
  for (Rule& r : rules)
    if (r.category < 0) r.category = guessCategory(r.name);
  if (sawRules && g_iniRulesVersion < kRulesVersion) {
    int added = 0;
    for (const Rule& d : defaultRules()) {
      bool have = false;
      for (const Rule& r : rules) have |= _stricmp(r.name.c_str(), d.name.c_str()) == 0;
      if (!have) rules.push_back(d), ++added;
    }
    PX_LOG("config: rules from an older version - %d new built-in rules added", added);
  }
  if (sawRules) v.rules = rules;
  v.scales = scales;
  v.details = details;
  if (sawPresets) v.userPresets = presets;
  v.profiles = profiles;
  v.activeProfile.clear();
  refresh();
  PX_LOG("config: loaded %s (%d jiggle rules)", path.c_str(), (int)v.rules.size());
  return true;
}
}  // namespace

bool load() {
  resetDefaults();
  if (parse(iniPath())) return true;
  // first start of physics.dll: carry over the SoftBody.dll settings
  std::string old = gameDir() + "SoftBody.ini";
  if (parse(old)) {
    PX_LOG("config: %s missing - settings taken from %s", iniPath().c_str(), old.c_str());
    return save();
  }
  PX_LOG("config: %s missing - writing defaults", iniPath().c_str());
  return save();
}

namespace {
// Writes the current values of the profile keys back into the active profile (changes made while it is active).
void snapshotActive() {
  for (Preset& p : v.profiles)
    if (_stricmp(p.name.c_str(), v.activeProfile.c_str()) == 0)
      for (auto& kv : p.values)
        if (Key* k = find(kv.first.c_str())) kv.second = k->value;
}
}  // namespace

bool save() {
  snapshotActive();
  FILE* f = fopen(iniPath().c_str(), "wb");
  if (!f) return false;
  fprintf(f, "; physics.dll %s settings. Saved by the DLL; edit while the game is closed, or call Physics.Reload().\r\n",
          PHYSICS_VERSION);
  std::string section;
  for (auto& k : g_keys) {
    std::string name = k.name;
    size_t dot = name.find('.');
    std::string sec = name.substr(0, dot);
    if (sec != section) {
      fprintf(f, "\r\n[%s]\r\n", sec.c_str());
      section = sec;
      if (sec == "general") {
        fprintf(f, "; the last preset picked (Custom after a change)\r\npreset=%s\r\n", v.preset.c_str());
        fprintf(f, "; built-in rule set this file has (newer built-in rules are added once)\r\nrulesVersion=%d\r\n", kRulesVersion);
        fprintf(f, "; performance profile: Auto (by zone) or Raid, Normal, City\r\nprofile=%s\r\n", v.profileMode.c_str());
      }
      if (sec == "cat") fprintf(f, "; per rule category (chest, hair, ears, tail, cloth, other): multipliers on its rules\r\n");
      if (sec == "profiles") {
        fprintf(f, "; zones (lower case) for the City profile, and battleground zones for the Raid profile (raid and\r\n"
                   "; battleground instances count anyway when IsInInstance is available)\r\n");
        fprintf(f, "cities=%s\r\nbattlegrounds=%s\r\n", joinList(v.cities).c_str(), joinList(v.battlegrounds).c_str());
      }
      if (sec == "foliage") {
        fprintf(f, "; model path substrings: models that bend (match) unless they contain an exclude word\r\n");
        fprintf(f, "match=%s\r\nexclude=%s\r\n", joinList(v.folMatch).c_str(), joinList(v.folExclude).c_str());
      }
    }
    if (sec != "cat" || name.rfind("cat.chest.", 0) == 0)  // the category keys: comment once
      fprintf(f, "; %s (default %g)\r\n", k.comment, k.def);
    fprintf(f, "%s=%g\r\n", name.substr(dot + 1).c_str(), k.value);
  }
  fprintf(f,
          "\r\n; Jiggle rules: [jiggle:AnyName] sections. model = path substrings (comma separated, * = any);\r\n"
          "; bones = bone numbers and/or keyN (key bone id); mode = spring (bone moves) or chain (bone swings, e.g.\r\n"
          "; tails); stiffness Hz, damping 0..1, strength, maxOffset yards (chain: radians), gravity (sag),\r\n"
          "; children 1/0 (move descendants too), enabled 1/0, root N (chain: swing about bone N's pivot). Physics.Dump(\"humanfemale\") lists a model's bones.\r\n");
  for (const Rule& r : v.rules) {
    fprintf(f, "\r\n[jiggle:%s]\r\ncategory=%s\r\nmodel=%s\r\nbones=%s\r\nmode=%s\r\n", r.name.c_str(),
            categoryName(r.category), joinList(r.models).c_str(), ruleBones(r).c_str(), r.mode == Mode::Chain ? "chain" : "spring");
    fprintf(f, "stiffness=%g\r\ndamping=%g\r\nstrength=%g\r\nmaxOffset=%g\r\ngravity=%g\r\n", r.stiffness, r.damping,
            r.strength, r.maxOffset, r.gravity);
    fprintf(f, "children=%d\r\nenabled=%d\r\n", r.children ? 1 : 0, r.enabled ? 1 : 0);
    if (r.root >= 0) fprintf(f, "root=%d\r\n", r.root);
  }
  fprintf(f,
          "\r\n; Size rules: [scale:AnyName] sections. model = path substrings as above; bones = N:factor (0.5..2,\r\n"
          "; 1 = normal size) or N:XxYxZ (forward x side x up), comma separated; children 1/0 (scale the bone's\r\n"
          "; descendants too); category (its whose-models mask applies); enabled 1/0.\r\n");
  for (const ScaleRule& r : v.scales) {
    fprintf(f, "\r\n[scale:%s]\r\ncategory=%s\r\nmodel=%s\r\nbones=%s\r\nchildren=%d\r\nenabled=%d\r\n", r.name.c_str(),
            categoryName(r.category), joinList(r.models).c_str(), scaleBones(r).c_str(), r.children ? 1 : 0,
            r.enabled ? 1 : 0);
  }
  fprintf(f,
          "\r\n; Mesh detail rules: [detail:AnyName] sections. model = path substrings as above; bones = bone numbers\r\n"
          "; to refine around (empty = the whole model, as many geosets as fit); geosets = submesh ids (empty = all);\r\n"
          "; level 0..2; smooth 1/0 (0 = split only); children 1/0 (the bones' descendants count); enabled 1/0.\r\n");
  for (const DetailRule& r : v.details) {
    fprintf(f, "\r\n[detail:%s]\r\nmodel=%s\r\nbones=%s\r\ngeosets=%s\r\nlevel=%d\r\nsmooth=%d\r\nchildren=%d\r\nenabled=%d\r\n",
            r.name.c_str(), joinList(r.models).c_str(), joinInts(r.bones).c_str(), joinInts(r.geosets).c_str(), r.level,
            r.smooth ? 1 : 0, r.children ? 1 : 0, r.enabled ? 1 : 0);
  }
  fprintf(f, "\r\n; Performance profiles: the values each one sets. Changes made while a profile is active are kept in it.\r\n");
  for (const Preset& p : v.profiles) {
    fprintf(f, "\r\n[profile:%s]\r\n", p.name.c_str());
    for (const auto& kv : p.values) fprintf(f, "%s=%g\r\n", kv.first.c_str(), kv.second);
  }
  if (!v.userPresets.empty())
    fprintf(f, "\r\n; Your presets ([preset:Name], saved by Physics.SavePreset): full key names and values.\r\n");
  for (const Preset& p : v.userPresets) {
    fprintf(f, "\r\n[preset:%s]\r\n", p.name.c_str());
    for (const auto& kv : p.values) fprintf(f, "%s=%g\r\n", kv.first.c_str(), kv.second);
  }
  fclose(f);
  return true;
}

bool get(const char* name, double& out) {
  Key* k = find(name);
  if (!k) return false;
  out = k->value;
  return true;
}

bool set(const char* name, double value) {
  Key* k = find(name);
  if (!k) return false;
  k->value = std::min(std::max(value, k->min), k->max);
  if (_strnicmp(name, "debug.", 6) != 0 && _strnicmp(name, "menu.", 5) != 0) v.preset = "Custom";
  refresh();
  return true;
}

bool setString(const char* name, const char* value) {
  if (_stricmp(name, "general.preset") == 0) return applyPreset(value);
  if (_stricmp(name, "general.profile") == 0) return setProfileMode(value);
  return false;
}

namespace {
Values g_snapV;
std::vector<double> g_snapKeys;
bool g_haveSnap = false;
}  // namespace

void snapshot() {
  g_snapV = v;
  g_snapKeys.clear();
  for (const Key& k : g_keys) g_snapKeys.push_back(k.value);
  g_haveSnap = true;
}

bool restore() {
  if (!g_haveSnap || g_snapKeys.size() != g_keys.size()) return false;
  v = g_snapV;
  for (size_t i = 0; i < g_keys.size(); ++i) g_keys[i].value = g_snapKeys[i];
  refresh();
  return true;
}

int count() {
  buildKeys();
  return (int)g_keys.size();
}
const Key& at(int i) { return g_keys[i]; }

bool setRule(int i, const std::string& key, const std::string& value) {
  if (i < 0 || i >= (int)v.rules.size()) return false;
  if (_stricmp(key.c_str(), "name") == 0) {
    if (trim(value).empty()) return false;
    v.rules[i].name = trim(value);
  } else {
    setRuleKey(v.rules[i], key, value);
  }
  v.preset = "Custom";
  refresh();
  return true;
}

// ------------------------------------------------------------------ presets
namespace {
std::vector<Preset> builtinPresets() {
  std::vector<Preset> out;
  out.push_back(Preset{"Off", {{"general.characters", 0}, {"general.foliage", 0}, {"general.grass", 0}}});
  const std::pair<const char*, double> levels[] = {{"Subtle", 0}, {"Natural", 0.4}, {"Bouncy", 1}, {"Marshmallow", 1.4}};
  for (const auto& l : levels) {
    Preset p{l.first, {{"general.characters", 1}, {"general.foliage", 1}, {"general.grass", 1}, {"general.bounce", l.second}}};
    for (int c = 0; c < kCategories; ++c)
      for (const char* m : {"strength", "stiffness", "damping", "maxOffset"})
        p.values.emplace_back(std::string("cat.") + kCatNames[c] + "." + m, 1.0);
    out.push_back(p);
  }
  return out;
}
const std::vector<Preset>& builtins() {
  static const std::vector<Preset> b = builtinPresets();
  return b;
}
}  // namespace

int builtinPresetCount() { return (int)builtins().size(); }

const Preset* findPreset(const std::string& name) {
  for (const Preset& p : builtins())
    if (_stricmp(p.name.c_str(), name.c_str()) == 0) return &p;
  for (const Preset& p : v.userPresets)
    if (_stricmp(p.name.c_str(), name.c_str()) == 0) return &p;
  return nullptr;
}

std::vector<std::string> presetNames() {
  std::vector<std::string> n;
  for (const Preset& p : builtins()) n.push_back(p.name);
  for (const Preset& p : v.userPresets) n.push_back(p.name);
  return n;
}

bool applyPreset(const std::string& name) {
  const Preset* p = findPreset(name);
  if (!p) return false;
  for (const auto& kv : p->values)
    if (Key* k = find(kv.first.c_str())) k->value = std::min(std::max(kv.second, k->min), k->max);
  v.preset = p->name;
  refresh();
  return true;
}

bool savePreset(const std::string& name) {
  std::string n = trim(name);
  if (n.empty() || n.find_first_of("[]\r\n") != std::string::npos || _stricmp(n.c_str(), "Custom") == 0) return false;
  for (const Preset& b : builtins())
    if (_stricmp(b.name.c_str(), n.c_str()) == 0) return false;
  Preset p{n, {}};
  for (const Key& k : g_keys)
    if (_strnicmp(k.name, "debug.", 6) != 0 && _strnicmp(k.name, "menu.", 5) != 0) p.values.emplace_back(k.name, k.value);
  auto it = std::find_if(v.userPresets.begin(), v.userPresets.end(),
                         [&](const Preset& x) { return _stricmp(x.name.c_str(), n.c_str()) == 0; });
  if (it != v.userPresets.end())
    *it = p;
  else
    v.userPresets.push_back(p);
  v.preset = n;
  return save();
}

bool deletePreset(const std::string& name) {
  auto it = std::find_if(v.userPresets.begin(), v.userPresets.end(),
                         [&](const Preset& x) { return _stricmp(x.name.c_str(), name.c_str()) == 0; });
  if (it == v.userPresets.end()) return false;
  v.userPresets.erase(it);
  return save();
}

// ------------------------------------------------------------------ performance profiles
namespace {
const Preset* findProfile(const std::string& name) {
  for (const Preset& p : v.profiles)
    if (_stricmp(p.name.c_str(), name.c_str()) == 0) return &p;
  return nullptr;
}

void switchProfile(const std::string& name) {
  const Preset* p = findProfile(name);
  if (!p || _stricmp(name.c_str(), v.activeProfile.c_str()) == 0) return;
  snapshotActive();
  for (const auto& kv : p->values)
    if (Key* k = find(kv.first.c_str())) k->value = std::min(std::max(kv.second, k->min), k->max);
  v.activeProfile = p->name;
  refresh();
  PX_LOG("profiles: %s (%s)", p->name.c_str(), v.context.c_str());
}

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), ::tolower);
  return s;
}
}  // namespace

std::vector<std::string> profileNames() {
  std::vector<std::string> n;
  for (const Preset& p : v.profiles) n.push_back(p.name);
  return n;
}

bool setProfileMode(const std::string& mode) {
  if (_stricmp(mode.c_str(), "auto") == 0) {
    v.profileMode = "Auto";
    v.context.clear();  // the next zone report picks one
    return true;
  }
  const Preset* p = findProfile(mode);
  if (!p) return false;
  v.profileMode = p->name;
  switchProfile(p->name);
  return true;
}

void zoneReport(const std::string& zone, const std::string& instanceType, int raidMembers) {
  std::string z = lower(zone), kind = lower(instanceType);
  bool bg = std::find(v.battlegrounds.begin(), v.battlegrounds.end(), z) != v.battlegrounds.end();
  bool city = std::find(v.cities.begin(), v.cities.end(), z) != v.cities.end();
  const char* ctx = (kind == "raid" || kind == "pvp" || kind == "arena" || bg || (raidMembers > 0 && val("profiles.raidGroups") != 0))
                        ? "Raid"
                        : city ? "City" : "Normal";
  std::string c = std::string(ctx) + " - " + zone + (kind.empty() || kind == "none" ? "" : " (" + kind + ")") +
                  (raidMembers > 0 ? ", raid of " + std::to_string(raidMembers) : "");
  bool changed = c != v.context;
  v.context = c;
  if (_stricmp(v.profileMode.c_str(), "Auto") == 0)
    switchProfile(ctx);
  else if (v.activeProfile.empty())
    switchProfile(v.profileMode);
  (void)changed;
}

}  // namespace px::cfg
