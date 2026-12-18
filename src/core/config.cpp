#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "common.h"

namespace px::cfg {

Values v{};
volatile long generation = 1;

namespace {

Key g_keys[] = {
    {"general.enabled", 1, 0, 1, "1 = physics on, 0 = everything off", 0},
    {"general.characters", 1, 0, 1, "1 = jiggle rules on character and creature bones", 0},
    {"general.foliage", 1, 0, 1, "1 = bushes, grass and other plants bend away from characters and sway", 0},
    {"general.grass", 1, 0, 1, "1 = ground clutter (grass, small flowers) bends away from characters walking through it", 0},
    {"general.distance", 60, 5, 300, "yards from the camera beyond which nothing is simulated", 0},
    {"general.timeScale", 1, 0, 4, "speed of the simulation (1 = real time)", 0},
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
    {"debug.grassXform", 8, 0, 15, "Gx transform stack holding a grass chunk's (camera-relative) world matrix", 0},
    {"debug.grassCamRel", 1, 0, 1, "1 = that matrix is relative to the camera", 0},
    {"debug.log", 0, 0, 1, "1 = log every model seen for the first time to Physics.log", 0},
};
constexpr int kCount = sizeof(g_keys) / sizeof(g_keys[0]);

const char* kDefaultMatch =
    "bush,shrub,fern,grass,plant,flower,reed,weed,kelp,seaweed,crop,wheat,corn,vine,cattail,lily,"
    "frond,thorn,bramble,cactus,mushroom,shroom,bulrush,pumpkin,cabbage,hay,leaf,ivy,sapling,heather,clover,"
    "coral,anemone,tallgrass,palmshort,smallpalm";
const char* kDefaultExclude = "tree,rock,boulder,stump,log,fence,building,wall,house,trunk,root";

std::string g_ini;

Key* find(const char* name) {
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

std::string joinList(const std::vector<std::string>& l) {
  std::string s;
  for (size_t i = 0; i < l.size(); ++i) s += (i ? "," : "") + l[i];
  return s;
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
  InterlockedIncrement(&generation);
}

// Built-in jiggle rules. Bone numbers come from Physics.Dump() on the 1.12 character models.
Rule makeRule(const char* name, const char* model, std::vector<int> bones, Mode mode, float hz, float zeta, float maxOff) {
  Rule r;
  r.name = name;
  r.models = splitList(model);
  r.bones = std::move(bones);
  r.mode = mode;
  r.stiffness = hz;
  r.damping = zeta;
  r.maxOffset = maxOff;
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
  return r;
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
    for (const std::string& t : splitList(value)) {
      if (t.rfind("key", 0) == 0)
        r.keyBones.push_back(atoi(t.c_str() + 3 + (t.size() > 3 && (t[3] == ':' || t[3] == '=') ? 1 : 0)));
      else if (!t.empty() && (isdigit((unsigned char)t[0])))
        r.bones.push_back(atoi(t.c_str()));
    }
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
  } else if (k == "children") {
    r.children = f != 0;
  } else if (k == "enabled") {
    r.enabled = f != 0;
  }
}

std::string ruleBones(const Rule& r) {
  std::string s;
  char b[32];
  for (int i : r.bones) {
    snprintf(b, sizeof b, "%s%d", s.empty() ? "" : ",", i);
    s += b;
  }
  for (int i : r.keyBones) {
    snprintf(b, sizeof b, "%skey%d", s.empty() ? "" : ",", i);
    s += b;
  }
  return s;
}

}  // namespace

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
  for (auto& k : g_keys) k.value = k.def;
  v.folMatch = splitList(kDefaultMatch);
  v.folExclude = splitList(kDefaultExclude);
  v.rules = defaultRules();
  refresh();
}

namespace {
// Reads an ini over the current values. False if the file can't be opened.
bool parse(const std::string& path) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  std::vector<Rule> rules;
  bool sawRules = false;
  std::string section;
  Rule* cur = nullptr;
  char line[2048];
  while (fgets(line, sizeof line, f)) {
    std::string s = trim(line);
    if (s.empty() || s[0] == ';' || s[0] == '#') continue;
    if (s[0] == '[') {
      size_t e = s.find(']');
      section = trim(s.substr(1, e == std::string::npos ? std::string::npos : e - 1));
      cur = nullptr;
      std::string low = section;
      std::transform(low.begin(), low.end(), low.begin(), ::tolower);
      if (low.rfind("jiggle", 0) == 0) {
        sawRules = true;
        rules.emplace_back();
        cur = &rules.back();
        size_t c = section.find_first_of(":. ");
        cur->name = c == std::string::npos ? section : trim(section.substr(c + 1));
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
    std::string full = section + "." + key;
    if (_stricmp(full.c_str(), "foliage.match") == 0) {
      v.folMatch = splitList(value);
    } else if (_stricmp(full.c_str(), "foliage.exclude") == 0) {
      v.folExclude = splitList(value);
    } else if (Key* k = find(full.c_str())) {
      k->value = std::min(std::max(atof(value.c_str()), k->min), k->max);
    }
  }
  fclose(f);
  if (sawRules) v.rules = rules;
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

bool save() {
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
      if (sec == "foliage") {
        fprintf(f, "; model path substrings: models that bend (match) unless they contain an exclude word\r\n");
        fprintf(f, "match=%s\r\nexclude=%s\r\n", joinList(v.folMatch).c_str(), joinList(v.folExclude).c_str());
      }
    }
    fprintf(f, "; %s (default %g)\r\n%s=%g\r\n", k.comment, k.def, name.substr(dot + 1).c_str(), k.value);
  }
  fprintf(f,
          "\r\n; Jiggle rules: [jiggle:AnyName] sections. model = path substrings (comma separated, * = any);\r\n"
          "; bones = bone numbers and/or keyN (key bone id); mode = spring (bone moves) or chain (bone swings, e.g.\r\n"
          "; tails); stiffness Hz, damping 0..1, strength, maxOffset yards (chain: radians), gravity (sag),\r\n"
          "; children 1/0 (move descendants too), enabled 1/0. Physics.Dump(\"humanfemale\") lists a model's bones.\r\n");
  for (const Rule& r : v.rules) {
    fprintf(f, "\r\n[jiggle:%s]\r\nmodel=%s\r\nbones=%s\r\nmode=%s\r\n", r.name.c_str(), joinList(r.models).c_str(),
            ruleBones(r).c_str(), r.mode == Mode::Chain ? "chain" : "spring");
    fprintf(f, "stiffness=%g\r\ndamping=%g\r\nstrength=%g\r\nmaxOffset=%g\r\ngravity=%g\r\n", r.stiffness, r.damping,
            r.strength, r.maxOffset, r.gravity);
    fprintf(f, "children=%d\r\nenabled=%d\r\n", r.children ? 1 : 0, r.enabled ? 1 : 0);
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
  refresh();
  return true;
}

int count() { return kCount; }
const Key& at(int i) { return g_keys[i]; }

}  // namespace px::cfg
