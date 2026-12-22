# physics.dll

Soft body, foliage and grass physics for the WoW 1.12.1 client (rigid bodies and water are planned). This
branch grew out of SoftBody.dll (tag `v0.1` on `master`).

Jiggle / soft-body physics for the WoW 1.12.1 (build 5875) client as used by Turtle WoW 1.18.1. It's a DLL
loaded through the VanillaFixes `dlls.txt`.

- **Character bones**: picked bones of character and creature models get a damped spring. *Spring* bones
  (chests) lag and bounce when the body accelerates, turns, lands or is hit; *chain* bones (hair, ears,
  tails, skirt flaps) swing behind their parent. Vertices weighted to a bone follow it, so the mesh deforms
  softly.
- **Bushes and plants** (M2 doodads whose path contains a word like `bush`, `fern`, `flower`, `reed`...)
  lean away from nearby characters and spring back, with optional wind sway.
- **Ground clutter** (grass and small flowers drawn by the terrain's detail-doodad system) parts around
  characters walking through it and wobbles back.

Settings live in `Physics.ini` next to WoW.exe. On first start it is copied from `SoftBody.ini` if that exists,
otherwise written with defaults. No log is written unless something goes wrong; set `debug.log=1` for a full
`Physics.log`. physics.dll turns itself off if SoftBody.dll is
loaded too; `deploy.cmd` takes SoftBody.dll out of `dlls.txt`.

## Source layout

| Folder | |
|---|---|
| `src/core` | startup, settings, log, Lua API, and the model pass: the `CM2Model::Animate` hook that hands each model to the modules |
| `src/softbody` | jiggle rules on character and creature bones |
| `src/foliage` | bushes and plants lean away from characters |
| `src/grass` | ground clutter bends around characters |

## Built-in rules

Female models (bone numbers checked against the skin weights `Physics.Dump` reports):

| Model | Chest (spring) | Chains |
|---|---|---|
| Human | 9, 10 | ponytail 31-37-42-47; flaps 7-14, 8-15 |
| Dwarf | 9 (one bone for the whole bust) | braids 29-38-45-58, 39-46-59, 30-40-47-60; flaps 8-14-24, 7-13 |
| Night elf | 9, 10 | back-of-head tuft 35-43-48; flaps 5-14, 6-15-22 |
| Gnome | none (its chest bones carry no vertices) | flaps 7-14, 8-15 |
| High elf (`bloodelf`) | 20, 21 | ponytail 38-50-65; ears 39-51, 44-57; flaps 8-16-25, 7-15, 9-17-26 |
| Orc | 9, 10 | ponytail 32-39-45-51, top 34-40-46-52; flaps 8-17-27, 7-16 |
| Undead (`scourge`) | 9, 10 | flaps 7-18-25, 8-19-26 |
| Tauren | 11, 12 | tail 9-18-30-46; braids 22-40-47-54, 23-41-48-55; ears 35, 36; flaps 7-16-28, 8-17-29 |
| Troll | 12, 13 | flaps 5-14-21, 6-15-22 |
| Goblin (Turtle HD) | 13, 15 | hair 37-53-66-79; ears 38-54, 39-55-68, 43-56, 44-57-70 |

Hair only moves for hairstyles whose mesh is weighted to those bones (long ponytails and braids); short styles
are rigid on the head bone.

The ini's `[jiggle:Name]` sections replace the built-in list once any exist. Other races need their own
rules: `/run Physics.Dump("character\\orc\\female")` writes every bone (parent, key bone id, pivot; x is
forward, y left, z up) and, per bone, how many vertices it moves and where (`skin` lines) to `Physics.log`, and `Physics.Poke(model, bone, x, y, z)` kicks a bone so you
can see which one it is.

```ini
[jiggle:OrcFemaleChest]
model=character\orc\female\
bones=12,13          ; bone numbers, and/or keyN for key bone ids
mode=spring          ; spring | chain
stiffness=4.5        ; Hz
damping=0.22         ; 0..1, lower = bouncier
strength=1
maxOffset=0.05       ; yards (chain: radians)
gravity=0            ; sag
children=1           ; move the bone's children along
enabled=1
```

Male models (same check). Belly and chest rules ship turned off: no male model has a belly bone, so the belly
rules spring the lower-spine bone alone (children off), which moves the midsection. Beards swing only on dwarf,
gnome, orc and tauren; the other races' beards are skinned to the jaw or head.

| Race | On by default | Off by default |
|---|---|---|
| Human | hair 28-34-39-50-61, flaps 5-12 / 6-13-19 | belly 2 |
| Dwarf | hair 32-41-46 / 33-42-47, beard 34, flaps 5-14 / 6-15-21 | chest 9,10, belly 2 |
| Gnome | beard 29, flaps 7-16 / 8-17 | belly 2 |
| Night elf | hair 30-39-49, ears 27-37 / 28-38, flaps 5-14 / 6-15-21 | belly 2 |
| High elf | hair 46, ears 47-52 / 50-51, flaps 5-12-25 / 8-16-27 / 6-13 | belly 1 |
| Orc | hair 31-40-46-52 / 32-41-47-53, beard 33, flaps 5-14 / 6-15-21 | chest 9,10, belly 2 |
| Undead | flaps 7-16-25 / 8-17-26 | belly 2 |
| Tauren | tail 7-15-27-47, braids 21-41-49 / 22-42-50, beard 38-48-53-60, ears 34,35, flaps 8-16-28 / 9-17 | belly 2 |
| Troll | hair 39, ears 36-44 / 38-45, flaps 5-10-20 / 7-12 | chest 15,16, belly 3 |
| Goblin | hair 34-47-52-63-72, ears 35-48-53 / 39-49-54, flaps 5-14-23 / 8-17-26 | belly 2 |

An existing Physics.ini gets new built-in rules once (`general.rulesVersion`), without touching the rules in it.

Creatures and Illusion toys (display morphs; the toys' recolors share a model, so one rule covers them all):

| Model | Rules |
|---|---|
| tiger (panthers, lions) | tail 43-49-54-59, ears 31,32 |
| wolf | tail 41,40,39,38 swinging about 42 (`root`), ears 45,46 |
| horse | tail 30-41-48-57, ears 52,53 |
| kodobeast | tail 41-44 |
| raptor | tail 16-28-36-43 |
| tallstrider (plainstriders) | tail feathers 7,8,9, wings 17-22 / 18-23, crest 27 |
| succubus | tail 16-25-33-48-60, hair 50-63-89, wings (off) |
| incubus_low | tail 11-18-30-40-51-60 |
| nagafemale\siren | tail 24..31 about 23 |
| nagamale | tail 25..32 about 24, head tendrils |
| salamander (Flamewaker) | tail 22..29 about 21, head tendrils |
| dryad (all six dryads) | tail 25-31-46, hair 48-67 / 49-68 |
| keeperofthegrove (the four wardens) | tail 37-47, hair 59-69 |
| harpy | tail 17-26, hair 53-63-68 / 54-64 / 55-65 |
| satyr | tail 22-29-38-46-61-71-73, hair 42-59-69 |
| worgen, worgenmage | tail 8, mane 9 |
| gnoll | tail 9-16-24 |

`root=N` on a chain rule swings each bone about bone N's pivot: for tails whose segments are siblings rather than
a chain (wolf, naga, siren, salamander), with bone weights growing toward the tip. `Physics.Nearest()` returns the
model path of the character nearest the camera, which in third person is the player (for finding a morph's model).

## Bone sizes

`[scale:Name]` sections make bones of matching models bigger or smaller. This is only visual, on your own screen:
hit boxes stay the same, and other players see nothing. `bones=31:2` doubles bone 31, and `bones=2:1.5x1x0.8`
sizes it forward x side x up (0.5 to 2). `children=1` scales the bone's child bones with it, so a whole tail or
ponytail grows; `children=0` scales only the vertices on that bone. Each rule has its own `enabled` switch, and the
`category`'s whose-models setting applies; `general.sizes` turns them all off.

The `sizes` module scales the bone matrices about each bone's pivot (`M * T(-P) * R^T S R * T(P)`), before the
jiggle pass, which then swings a bigger part proportionally further. In the menu, the bone picker's **Size** slider
writes to a "Sizes <model>" rule, and the **Sizes** tab lists and edits every rule. Lua: `Physics.Scales`, `Scale`,
`SetScale`, `AddScale`, `DeleteScale`, `BoneSize(path, bone [, size])`. Items attached to a resized bone (helmets,
weapons) resize with it.

## Mesh detail and the model viewer

`[detail:Name]` sections add smooth (Loop) subdivision to matching models: `model=` path parts, `bones=` to refine
only near those bones (empty = the whole model, as many geosets as fit the client's 16-bit limits), `geosets=`,
`level=` 0-2, `smooth=` 1/0, `children=` 1/0, `enabled=` 1/0. `general.detail=0` turns them all off. The
Advanced menu's Detail tab edits them, with the bone picker for `bones=` and live stats (triangles added, memory).
Every character or creature using the same model file shares one mesh, so a rule changes all of them.

`/physics view [unit]` opens a full-screen model viewer with mesh debug lines: wire (yellow = faces made by the
subdivision), face and vertex normals, flipped faces, open borders, and vertices with too many bone weights. Drag
or use the sliders to spin, zoom and move it; Pause holds a pose (`<` and `>` step it); hidden geosets are skipped
unless "Show hidden geosets" is ticked. `Physics.DebugView(mask, unit)` draws the same lines over a unit in the world.

## Config menu

`/physics` (or `/softbody`, or the minimap button) opens the settings window. Its Lua lives inside the DLL
(`src/menu/menu.lua`, built in as the `MENU_LUA` resource) and runs every time the UI loads, so there is no addon
folder to install. Changes apply at once; **Save** writes `Physics.ini`, while **Cancel** or Escape undoes every
change made since the window opened.

- **Simple**: master switch, preset (with Save as and Delete), the Subtle - Bouncy slider, a switch for each body
  part, plants and grass, "only my character", and the performance profile.
- **Advanced**:
  - **Body**: each category's multipliers and whose models it applies to.
  - **Rules**: every jiggle rule, with search, on/off, category, mode, sliders, models and bones.
  - **Bone picker**: lists the bones of your target (or you); click a bone to kick it, tick it to add it to the rule.
    **Test** kicks the rule's bones.
  - **Plants**, **Grass** and **Performance** tabs.

Every control's tooltip is the setting's description from the DLL. `/physics on` and `/physics off` flip the master
switch.

## Who gets physics

`who.self`, `who.group`, `who.players` and `who.npcs` turn jiggle rules on or off for your character (and pet),
your party and raid (and their pets), other players, and NPCs and creatures. Each category also has
`cat.<name>.who`: 1 you, 2 your group, 4 other players, 8 NPCs, added up (15 = all). Models that belong to no
unit (character previews in the UI, for example) always jiggle. A few times a second the DLL walks the visible
units (ClntObjMgrEnumVisibleObjects 0x468380, ClntObjMgrObjectPtr 0x468460, GetGUIDFromName 0x515970 for the
party, raid and pet tokens) and reads each unit's CM2Model pointer at CGUnit_C+0xD8 (`debug.unitModelOffset`,
found with `Physics.FindModelOffset()` in dev builds). `Physics.Who()` counts the models per class.

## Performance profiles

Raid, Normal and City each hold the `who.*` switches, `general.maxModels`, `general.distance`,
`foliage.playerOnly`, `general.foliage` and `general.grass`. With `general.profile=Auto` the DLL runs a small Lua
chunk every 2 seconds (FrameScript_Execute 0x704CD0) that reports the zone, the instance type (IsInInstance, when
ClassicAPI provides it) and the raid size: raid and battleground instances, the `profiles.battlegrounds` zones and
(with `profiles.raidGroups`) raid groups use Raid; the `profiles.cities` zones use City; everywhere else Normal.
Set `general.profile` (or `Physics.Profile("City")`) to pin one. Changes made while a profile is active stay in
that profile, so Normal keeps your own settings. Defaults: Raid = you and your group only, nearest 10, 40 yards,
only you push plants; City = no NPCs, nearest 15, 40 yards, only you push plants.

## Categories, presets and the bounce slider

Every jiggle rule has a `category` (chest, belly, hair, ears, tail, cloth, other; guessed from the rule's name when the
ini doesn't say). Each category has `cat.<name>.enabled`, `.strength`, `.stiffness`, `.damping` and `.maxOffset`
keys that multiply its rules. `general.bounce` moves everything from Subtle (0) toward Bouncy (1, up to 1.5):
softer springs, less damping, wider swings, plants that bend further. Presets: Off, Subtle (default), Natural
(0.4), Bouncy (1), Marshmallow (1.4), plus your own, saved as `[preset:Name]` sections. A bone in a rule can carry
a weight: `bones=9,10:0.5` (0 turns it off). `general.maxModels` caps how many characters jiggle at once (the
nearest).

## Lua API

The table is `Physics`; `SoftBody` is the same API under the old name. See the top of `src/core/lua_api.cpp`
for every function; the menu ones are Categories, Rules, Rule, SetRule, Presets, Preset, SavePreset,
DeletePreset and Bones.


| Function | |
|---|---|
| `Physics.Get(key)` / `Set(key, value)` / `Save()` / `Reload()` / `Defaults()` / `Keys()` | numeric settings (`general.*`, `foliage.*`, `grass.*`, `debug.*`) |
| `Physics.Status()` | enabled, modelTypes, instances, jiggleModels, jiggleBones, plantsBent, pushers, simUsPerSecond, pathOffset, grassRefillsPerSec, grassTuftUpdatesPerSec, grassChunks, grassTuftsMoving |
| `Physics.Dump(filter)` / `Models(filter)` | bones / model paths to the log |
| `Physics.Poke(filter, bone, x, y, z)` | kick a bone (world yards/s) |
| `Physics.FakePush(x, y, z [, seconds [, radius]])` (dev builds) | a virtual character that pushes plants and grass |
| `Physics.GrassChunks([x, y, z])` (dev builds) | chunk count and the nearest grass chunk |

## How it works

| What | Where |
|---|---|
| Bones | Hook after `CM2Model::Animate` 0x714260. Bone matrices (bone-local to view space) are at model+0x94; the spring runs in world space (scene +0x9C view, +0xDC inverse view) and the offset is post-multiplied onto the bone and its descendants. Model path: CM2Shared+0x20; M2 header: CM2Shared+0x130 (v256 layout). |
| Plants | Same hook: a world-space shear (lean grows with height above the model's base) on every bone of the doodad. Pushers are the character/creature models of the world scene from the previous frame. |
| Grass | `CDetailDoodadGeom::Fill` 0x6B2600 is replaced by the same code plus a per-tuft bend; `Render` 0x6B2D60 marks the vertex buffer invalid (CGxBuf+0x1C) for chunks near a character, so they refill every frame while something moves. Grass is chunk-local: the chunk origin is Gx transform 8 (camera-relative) plus the camera at 0xC7CF20. |
| Threads | `M2UseThreads` defaults to 1, so the simulation is guarded by one lock. |

## Build

`build.cmd` (VS 2022 x86 on D:) builds `build\physics.dll`; `deploy.cmd` copies it next to WoW.exe and lists it in
`dlls.txt`. A copy loaded by a running client is renamed out of the way, so that client keeps the old build
until it restarts.
