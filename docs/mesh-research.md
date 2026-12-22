# Model mesh research (T49)

How the 1.12.1 (5875) client turns an M2 model into vertex and index buffers and draws it. This is groundwork for
smart subdivision (T50 and T51). Addresses are WoW.exe 1.12.1. Findings were checked live on 2026-12-19 on Testhum
with `Physics.MeshInfo` and `Physics.MeshRebuild`, two debug functions in physics.dll.

## The skin profile

`CM2Shared+0x138` points to the model's skin profile (a "view"). In 1.12 the views sit inside the M2 file itself;
this pointer is the level of detail in use. Its layout (vanilla, M2 version 256):

| Offset | Field | Meaning |
|---|---|---|
| +0x00 / +0x04 | nVertices / vertexList | u16 per vertex: an index into the M2 header's vertex array (`hdr+0x48`, 0x30 bytes each) |
| +0x08 / +0x0C | nTriIndices / triangles | u16 per triangle corner: an index into vertexList |
| +0x10 / +0x14 | nProps / props | u32 per vertex: the 4 bone indices, as indices into the submesh's bone palette |
| +0x18 / +0x1C | nSubmeshes / submeshes | 0x20 bytes each (below) |
| +0x20 / +0x24 | nTexUnits / texUnits | 0x18 bytes each; +4 = the submesh index (one draw batch each) |
| +0x28 | lod | |

Submesh (0x20 bytes):

| Offset | Field |
|---|---|
| +0x00 | id (geoset id: hair style, gear piece and so on) |
| +0x04 / +0x06 | startVertex / nVertices |
| +0x08 / +0x0A | startTriangle / nTriangles (both in indices, 3 per triangle) |
| +0x0C / +0x0E | nBones / startBone: the bone palette |
| +0x10 | maximum bone influences |
| +0x14 | center |

Live examples:

| Model | Vertices | Triangles | Submeshes | Notes |
|---|---|---|---|---|
| Human female | 6,174 | 7,649 | 64 | Body submesh has a 35-bone palette, up to 4 influences |
| Human male | 4,675 | 5,628 | 57 | |
| Wall candelabra | 200 | 168 | 3 | |

## Buffers (CM2Shared)

| Offset | What |
|---|---|
| +0x140 / +0x144 | Index buffer `CM2Shared_idx` and its stream. u16 indices. |
| +0x148 / +0x14C | Vertex buffer `CM2Shared_vtx` and its stream. Stride 0x30. |
| +0x150 | Non-null: indices are absolute (vertex base 0). Null: each submesh's indices are relative to its startVertex. Characters have it set. |
| +0x158 | A copy of the submesh table. The index builder writes each submesh's startTriangle into it; the draw uses it. |
| +0x15C | Number of copies of the mesh packed into the buffers (doodad batching, `M2BatchDoodads`). 1 for characters. |

- **`0x71DAB0` builds the index buffer** (`CM2Shared`, thiscall). For each copy and submesh it writes
  `triangles[i] + base`. It only runs when +0x140 is null, or when the stream says it needs refilling.
- **`0x71DC80` builds the vertex buffer** (thiscall). For each copy and submesh, for each vertex in
  `[startVertex, startVertex + nVertices)`, it copies the 0x30-byte M2 vertex `hdr.vertices[vertexList[i]]` and
  overwrites its bone bytes (+0x10) with `props[i]`, plus a per-copy palette offset.
  - The vertex format is the raw M2 vertex: position, 4 weights, 4 bone indices, normal, 2 UVs.
- **`0x71DFF0` frees all four buffers** and clears the pointers. The next draw then rebuilds them.
  - Calling it at runtime works: a new vertex buffer and new streams were created, and the model drew normally.
- **GxBuf functions:**
  - `0x58A160`: create (ecx 0 = vertex, 1 = index).
  - `0x589F80`: create stream (edx = stride).
  - `0x58A010`: is filled.
  - `0x58A080`: lock.
  - `0x58A0A0`: unlock.
  - `0x58A1A0`: free buffer.
  - `0x58A040`: free stream.
  - `0x58A140`: dynamic buffer (used by the CPU path).

## Two render paths (chosen in the scene draw at 0x70CDE0 and 0x70D460)

1. **Vertex shaders (`M2UseShaders` = 1, the default and what this client uses).** It uses the static buffers
   above, and the GPU skins with the submesh's bone palette in vertex shader constants (PS1FX found the palettes
   reaching c204).
   - Each model *type* has one copy of the mesh, shared by every instance.
2. **CPU skinning (`M2UseShaders` = 0).**
   - `0x719B20` / `0x719AC0` (CM2Model) lock a dynamic buffer (0x20-byte vertices: position, normal, UV) per
     submesh.
   - They skin it through the function pointer `0xCF04C8`: `0x71A720`, or `0x71A9E0` with SSE (set at 0x70E138).
   - `model+0x98` holds the per-submesh visibility (geosets).
   - There is also a per-model index buffer, `CM2Model_idx` (model+0x400/+0x404, built near 0x711725).

Both paths read the same skin profile and header vertex array, so a denser mesh fed in there reaches either path.

## How subdivision can plug in (plan for T50)

- **Build the denser mesh once per model type**, on a worker thread:
  - Make a new header vertex array: the original vertices first, unchanged at the same indices, with the new ones
    appended.
  - Make a new vertexList, triangles, props and submesh table.
  - Point `hdr+0x44` / `hdr+0x48` at them and overwrite the skin profile **in place**. Never repoint
    `CM2Shared+0x138`: the clone code (0x70EDCB) compares it with the first profile in the file, and when they
    differ it copies the source model's `+0x9C`, null for older models (crash at 0x70EE37).
  - Keep the original pointers, to restore them later.
  - Anything else reading the header vertices still finds the original vertices where it expects them.
- **Then call `0x71DFF0`** so the next draw builds the new buffers. Turning subdivision off restores the pointers
  and calls it again.
- **Submesh ids, texUnits and the bone palettes stay the same**, so geosets, textures and attachments keep working.
- **New vertices take their parents' palette indices** (all inside the submesh's palette), keeping the 4 strongest
  influences, renormalised.
- **Limits and checks:**
  - **Index range:** indices are u16 and absolute on characters, so the whole model must stay under 65,536 vertices.
    The human female is 6,174 vertices: level 1 on the whole model (about 18,000) fits, level 2 only for chosen bones.
  - **Palette size:** per submesh it can't grow, but subdivision never adds bones.
  - **Shared buffer:** `CM2Shared+0x15C` > 1 (batched doodads) replicates the mesh, so it multiplies the buffer size.
  - **Per type, not per model:** every instance of that model type gets the new mesh. A per-unit choice (who mask)
    would need a second CM2Shared, or a per-model swap at draw time. It's simplest to treat "who" as "only model
    types near you", or to leave it out.
