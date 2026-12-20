# Water rendering research (T36)

Client 1.12.1 (build 5875), checked live on Testhum at the lake in Northshire Valley (Elwynn Forest) on 2026-12-19
with the research probe (`Physics.Probe(seconds)` and `Physics.WaterTest(amp)`, `src/core/probe.cpp`).

## Summary

- **Terrain water is built once per chunk, not every frame.** Each liquid chunk has its own 81-vertex buffer, filled
  from positions stored in the liquid object. The buffer is filled again on the next draw once it is marked invalid.
- **That gives a clean way in for ripples (T37):** change the heights in the liquid object and clear the buffer's
  valid byte; the client's own fill code rebuilds the surface. Tested live: a 3-yard bump around the character shows
  on the next frame and goes away when the heights are put back.
- Water is drawn with the fixed-function pipeline (no vertex shader), alpha blended, without depth writes.

## Where water is drawn

- Frame log (probe): every water surface is an 81-vertex triangle strip (`DrawIndexedPrimitive`, 9x9 grid per map
  chunk), drawn from `0x68DF34 < 0x685536 < 0x6816DA < 0x482E7A` (the world render). wowatmos found the same draws.
- `0x685480` (inside the function that calls `0x685536`) walks the list of liquid chunks to draw this frame:
  head `0xC7CB1C`, next = `[*(0xC7CB14) + node + 4]`. The list only exists while the frame renders (it is empty
  from Lua), so the probe records the objects in a hook on `0x68DE40` instead.
  For each node it pushes the map chunk's position relative to the camera (`node+0x1C` -> chunk, world position at
  chunk+0x6C, camera at `0xC7CF20`) on Gx transform stack 8, then calls `0x68DF70` (setup) and
  `0x68DE40(type)` (draw).
- `0x68DE40` (thiscall, liquid object, type; `ret 4`): gets the buffers if missing (`0x68CC60`), then by type:
  0 -> `0x68DB90`, 1 -> `0x68DAB0`, 2 -> `0x68DCA0`. The lake's chunks are type 0.
- Each draw function: if the vertex buffer is not valid (`0x58A010`: GxBuf+0x1C and +0x1D both non-zero), lock it
  (`0x58A080`), fill it (`0x68D790` for type 0, `0x68D690` type 1, `0x68D890` type 2), unlock (`0x58A0A0`); the same
  for the index buffer with `0x68D9B0(tile type)` (index count stored at object+0x408); then draw.

## The liquid object (one per map chunk with liquid)

| Offset | What |
|---|---|
| +0x0C | per-vertex data, 8 bytes x 81 (two u16 the fill scales into texture coordinates; type 1 reads a byte into a table at `0xC81768`, probably depth/alpha) |
| +0x10 | tile flags, 8 x 8 bytes; low nibble = liquid type of the tile (0x0F = no liquid); the index builder only emits tiles of the requested type |
| +0x1C | the owning map chunk (world position at +0x6C) |
| +0x34 | 81 positions (vec3, 12 bytes each, chunk-local: x and y run from 0 to -33.33, z = water height minus chunk z) |
| +0x400 | vertex GxBuf (81 vertices x 40 bytes) |
| +0x404 | index GxBuf (192 u16) |
| +0x408 | index count |

Seen live: chunk at (-8766.7, -333.3, 67.5), vertex z 2.70 -> water surface at 70.20 (the character stood at 68.76,
swimming). Vertices are 33.33 / 8 = 4.17 yards apart.

- Vertex format (40 bytes): position (12), normal (12, always 0,0,1 from the fill), then texture data (16).
- Buffers come from a pool (`0x68CC60` takes a pair from the free list at `0xC81B84`/`0xC81B88` or creates
  them with `0x58A140`; `0x68CEA0` gives them back, called from `0x6A6BE8` when a chunk unloads).

## Other liquid code (not the terrain water surface)

- `0x670210` -> `0x67C720` on the manager at `0xC6326C` (Lighting's notes) runs three renderers (+0x28, +0x2C,
  +0x30), each with five passes. The one checked (`0x675AC0`) is a particle list (age against frame time, quads facing
  the camera, a dynamic buffer of 0x14-byte vertices filled every frame): likely splashes or waterfall spray.
- `0x670240` -> `0x69A3E0` (called from `0x483654`): fading records (0x34 bytes) in a table at `0xCA05F0`; probably a
  splash/footprint effect.
- Per-frame Gx locks seen at the lake (3 s, 71 frames): `0x68FF7F`/`0x68FF9B` once a frame (0x24-byte vertices,
  inside `0x68F0xx`-`0x6902A5`; not the water surface), grass `0x6B27A6`, and UI/text.

## Still open

- **WMO liquids** (canals, fountains, cave pools): not seen at this lake. Probe near WMO water (Stormwind canals)
  with `Physics.Probe(3)` to get their draw chain; the WMO group liquid (MLIQ) is likely its own buffer and fill.
- **Ocean** (type 1?) and **magma/slime** (type 2?) are guesses from the draw function split; confirm on a coast.

## What this means for the water tasks

- **T37 ripples and wakes:** keep a height field per nearby chunk (9x9, or finer by changing only the drawn heights),
  write `base z + ripple` into object+0x34 and clear vertex GxBuf+0x1C each frame for the chunks that changed; put
  the base heights back when a ripple dies out or the chunk leaves. Cost: an 81-vertex refill per changed chunk per
  frame. 4.17-yard spacing is coarse for wakes: finer ripples need either more vertices (a denser buffer of our own,
  drawn instead of the client's) or a normal/texture effect.
- **T39 floating doodads** can read the water height from object+0x34 (plus chunk z) under the doodad.
- **T41 splash** can start a ripple ring at the entry point.
- The physics height is separate (collision and swimming use the MCLQ data, not these positions), so ripples are
  visual only.

## Plan: denser water near the player (T53-T58)

The client's water is a 9x9 grid per chunk (4.17 yards apart), too coarse for wakes. The plan swaps the liquid
objects' buffers near the player for denser ones of our own, so the client still draws them with its own states,
textures, fog and order.

- **Draw facts this relies on** (`0x68DB90`, type 0): the batch passed to `0x58A830` is
  `{primitive 4, start 0, count = [object+0x408] (u16), min index 0, max index 0x50}`. The index count comes from the
  object, but **the highest vertex index is hard-coded to 80** (`mov word [ebp-4], 0x50` at `0x68DC8B`; the same in
  the other two draw functions). A denser buffer therefore needs that value changed while our chunk draws: a hook on
  `0x68DE40` marks "ours", and a hook on `0x58A830` writes our vertex count - 1 into the batch.
- **T53 buffers:** for chunks within the radius, create a vertex GxBuf of (8N+1)^2 x 40 bytes and an index GxBuf
  (`0x58A140`), put them in object+0x400/+0x404, keep their valid bytes (+0x1C/+0x1D) set so the client never refills
  them, and store the index count in +0x408. Put the client's own buffers back when the chunk leaves the radius,
  before `0x68CEA0` returns buffers to the pool (chunk unload: hook it), and on DLL unload.
- **T54 fill:** call the client's fill for the type (`0x68D790` / `0x68D690` / `0x68D890`, thiscall with an output
  pointer) into a scratch 81-vertex array, then upsample: heights bicubic, the rest bilinear. Indices from our own
  strip builder over the 8x8 tiles, honouring the tile flags (+0x10) so shorelines and holes match.
- **T55 borders:** sample all dense chunks from one world-aligned grid; next to a client chunk keep the border on the
  coarse straight edges with no ripple height, and fade ripples to zero near the edge of the dense area. A water
  wireframe in the debug view to check.
- **T56 visibility:** water is fixed-function with a (0,0,1) normal and no lighting, so heights alone barely show
  from above; bend the texture coordinates with the slope and lift crests through alpha/brightness if the format or a
  texture stage allows. Captures at 0, 4 and 8 subdivisions.
- **T57 cost:** refill a dense chunk only when its heights changed this frame, with a per-frame budget (all 9 chunks
  at 8 subdivisions moving = about 1.5 MB of vertices a frame).
- **T58 settings:** water.detail (0, 2, 4, 8), water.radius, water.ripples, strength; per performance profile; a
  Water tab with stats.
- **T37 ripples** then run a damped wave equation on a world-aligned grid around the player at the dense spacing,
  with wakes from units moving in water, written into the dense vertices.
- Decision D11 (sheet): default 4 subdivisions (1.04 yd, 1,089 vertices a chunk) over the 3x3 chunks around you, 8
  as an option.
