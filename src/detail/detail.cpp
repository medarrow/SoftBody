// Mesh detail module (see detail.h).
//
// Loop subdivision on triangle meshes, one submesh (geoset) at a time:
// - Topology uses welded vertices (same position), so the split edges and the smoothed positions agree on both sides
//   of a UV or normal seam and no cracks open; the new vertices themselves stay per side (their own UV and normal).
// - Edges with one face (open borders) or more than two (non-manifold) are creases: midpoint rules there, and border
//   vertices never move, since a geoset's border meets the next geoset's.
// - Refining only near chosen bones: faces with enough weight on those bones are "red" (split in 4); closure turns a
//   face with two split edges red too, and a face with one split edge is bisected ("green"), so the mesh stays
//   watertight. Smoothing moves only vertices whose faces are all red, and uses the Loop edge rule only between two
//   red faces, so the shape outside the refined area is unchanged.
// Limits: skin vertex and triangle offsets are u16 (startTriangle counts indices), so a model keeps under 65,536
// vertices and about 21,800 triangles; whole-model rules refine as many geosets as fit, body (id 0) first.

#include "detail.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

#include "common.h"
#include "config.h"
#include "models.h"

namespace px::detail {

namespace {

// ---------------------------------------------------------------- the mesh, as the skin profile describes it
struct Vtx {
  float p[3];
  uint8_t w[4];   // weights (sum 255)
  uint8_t gb[4];  // bone numbers (the header vertex's own bytes)
  float n[3];
  float uv[2], uv2[2];
  uint8_t pal[4];  // bone palette slots (skin props)
  uint8_t made = 0;  // 1 = created by subdivision
};

struct Sub {
  uint8_t raw[0x20];
  uint16_t get(int off) const {
    uint16_t v;
    memcpy(&v, raw + off, 2);
    return v;
  }
  void set(int off, size_t v) {
    uint16_t x = (uint16_t)v;
    memcpy(raw + off, &x, 2);
  }
  uint16_t id() const { return get(0); }
  uint16_t vStart() const { return get(4); }
  uint16_t vCount() const { return get(6); }
  uint16_t tStart() const { return get(8); }
  uint16_t tCount() const { return get(0xA); }
};

struct Mesh {
  std::vector<Vtx> v;
  std::vector<uint16_t> t;  // absolute skin vertex indices, 3 per triangle
  std::vector<Sub> s;
};

constexpr int kSkinSize = 0x2C;

bool loadInner(uintptr_t hdr, uintptr_t skin, Mesh& m) {
  uint32_t nV = rd<uint32_t>(skin + 0), nT = rd<uint32_t>(skin + 8), nP = rd<uint32_t>(skin + 0x10);
  uint32_t nS = rd<uint32_t>(skin + 0x18), nHdr = rd<uint32_t>(hdr + m2::HdrVertexCount);
  uintptr_t vl = rd<uintptr_t>(skin + 4), tr = rd<uintptr_t>(skin + 0xC), pr = rd<uintptr_t>(skin + 0x14);
  uintptr_t sb = rd<uintptr_t>(skin + 0x1C), hv = rd<uintptr_t>(hdr + m2::HdrVertices);
  if (nV == 0 || nV > 65535 || nP != nV || nT == 0 || nT > 400000 || nS == 0 || nS > 1024) return false;
  if (!validPtr(vl) || !validPtr(tr) || !validPtr(pr) || !validPtr(sb) || !validPtr(hv)) return false;
  m.v.resize(nV);
  for (uint32_t i = 0; i < nV; ++i) {
    uint16_t hi = rd<uint16_t>(vl + i * 2);
    if (hi >= nHdr) return false;
    const uint8_t* src = reinterpret_cast<const uint8_t*>(hv + (uintptr_t)hi * m2::VertexSize);
    Vtx& x = m.v[i];
    memcpy(x.p, src, 12);
    memcpy(x.w, src + 12, 4);
    memcpy(x.gb, src + 16, 4);
    memcpy(x.n, src + 20, 12);
    memcpy(x.uv, src + 32, 8);
    memcpy(x.uv2, src + 40, 8);
    uint32_t pp = rd<uint32_t>(pr + i * 4);
    memcpy(x.pal, &pp, 4);
  }
  m.t.resize(nT);
  memcpy(m.t.data(), reinterpret_cast<const void*>(tr), nT * 2);
  m.s.resize(nS);
  memcpy(m.s.data(), reinterpret_cast<const void*>(sb), nS * 0x20);
  for (const Sub& s : m.s)
    if ((uint32_t)s.vStart() + s.vCount() > nV || (uint32_t)s.tStart() + s.tCount() > nT) return false;
  for (uint16_t i : m.t)
    if (i >= nV) return false;
  return true;
}

bool loadSafe(uintptr_t hdr, uintptr_t skin, Mesh& m) {
  __try {
    return loadInner(hdr, skin, m);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// ---------------------------------------------------------------- vertex math
V3 pos(const Vtx& v) { return V3{v.p[0], v.p[1], v.p[2]}; }
void setPos(Vtx& v, V3 p) { v.p[0] = p.x, v.p[1] = p.y, v.p[2] = p.z; }

// Weights of two parents, half each: the strongest palette slots, renormalised to 255. maxInf is the submesh's
// influence count (+0x10): the vertex shader reads only that many weights, so more would lose weight and pull the
// vertex toward the view origin (in front of everything at the same screen spot).
void blendWeights(const Vtx& a, const Vtx& b, Vtx& out, int maxInf) {
  float acc[256] = {};
  uint8_t gbOf[256] = {};
  bool used[256] = {};
  const Vtx* src[2] = {&a, &b};
  for (const Vtx* s : src)
    for (int k = 0; k < 4; ++k)
      if (s->w[k]) {
        acc[s->pal[k]] += s->w[k] * 0.5f;
        gbOf[s->pal[k]] = s->gb[k];
        used[s->pal[k]] = true;
      }
  int best[4] = {-1, -1, -1, -1};
  for (int p = 0; p < 256; ++p) {
    if (!used[p]) continue;
    for (int k = 0; k < maxInf; ++k)
      if (best[k] < 0 || acc[p] > acc[best[k]]) {
        for (int j = maxInf - 1; j > k; --j) best[j] = best[j - 1];
        best[k] = p;
        break;
      }
  }
  float sum = 0;
  for (int k = 0; k < 4; ++k)
    if (best[k] >= 0) sum += acc[best[k]];
  int total = 0;
  for (int k = 0; k < 4; ++k) {
    if (best[k] < 0 || sum <= 0) {
      out.w[k] = 0, out.pal[k] = 0, out.gb[k] = 0;
      continue;
    }
    out.w[k] = (uint8_t)std::lround(acc[best[k]] / sum * 255.0f);
    out.pal[k] = (uint8_t)best[k];
    out.gb[k] = gbOf[best[k]];
    total += out.w[k];
  }
  if (sum > 0 && total != 255) out.w[0] = (uint8_t)(out.w[0] + (255 - total));  // the strongest takes the rounding
}

float weightOn(const Vtx& v, const std::vector<char>& bones) {
  float s = 0;
  for (int k = 0; k < 4; ++k)
    if (v.w[k] && v.gb[k] < bones.size() && bones[v.gb[k]]) s += v.w[k] / 255.0f;
  return s;
}

// ---------------------------------------------------------------- one level of subdivision
struct Edge {
  int f[2] = {-1, -1};
  int nf = 0;
  bool split = false;
};

inline uint64_t ekey(int a, int b) { return a < b ? ((uint64_t)a << 32) | (uint32_t)b : ((uint64_t)b << 32) | (uint32_t)a; }

struct WeldKey {
  int32_t x, y, z;
  bool operator==(const WeldKey& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct WeldHash {
  size_t operator()(const WeldKey& k) const { return ((size_t)k.x * 73856093u) ^ ((size_t)k.y * 19349663u) ^ ((size_t)k.z * 83492791u); }
};

// refine[si]: submesh si takes part. bones: empty = every face of a refined submesh, else faces near those bones.
bool subdivide(const Mesh& in, const std::vector<char>& refine, const std::vector<char>& bones, bool smooth, Mesh& out,
               int& redFaces) {
  out.v.clear();
  out.t.clear();
  out.s = in.s;
  redFaces = 0;
  // Triangles may use vertices of another submesh's range (the head does): those corners are kept as references to
  // the old index (high bit set) and resolved once every submesh has its new range.
  std::vector<int32_t> tt;
  tt.reserve(in.t.size() * 4);
  std::vector<int> owner(in.v.size(), -1);
  for (size_t si = 0; si < in.s.size(); ++si)
    for (int i = in.s[si].vStart(); i < in.s[si].vStart() + in.s[si].vCount() && i < (int)in.v.size(); ++i)
      if (owner[i] < 0) owner[i] = (int)si;
  std::vector<size_t> newStart(in.s.size(), 0);
  const int32_t kOld = (int32_t)0x80000000;
  for (size_t si = 0; si < in.s.size(); ++si) {
    const Sub& sub = in.s[si];
    int vs = sub.vStart(), vc = sub.vCount(), ts = sub.tStart(), tc = sub.tCount();
    size_t newVs = out.v.size(), newTs = tt.size();
    newStart[si] = newVs;
    // a corner: inside this submesh's range -> its new local index; outside -> a reference to the old index
    auto ref = [&](int oldIdx) -> int32_t { return oldIdx >= vs && oldIdx < vs + vc ? (int32_t)(newVs + (oldIdx - vs)) : (kOld | oldIdx); };
    if (!refine[si] || tc < 3) {
      for (int i = 0; i < vc; ++i) out.v.push_back(in.v[vs + i]);
      for (int i = 0; i < tc; ++i) tt.push_back(ref(in.t[ts + i]));
    } else {
      int nf = tc / 3;
      int maxInf = std::min(4, std::max(1, (int)sub.get(0x10)));
      // weld by position
      std::vector<int> weld(vc);
      std::vector<V3> wpos;
      std::unordered_map<WeldKey, int, WeldHash> wmap;
      for (int i = 0; i < vc; ++i) {
        V3 p = pos(in.v[vs + i]);
        WeldKey k{(int32_t)std::lround(p.x * 2000.0f), (int32_t)std::lround(p.y * 2000.0f), (int32_t)std::lround(p.z * 2000.0f)};
        auto it = wmap.find(k);
        if (it == wmap.end()) {
          wmap.emplace(k, (int)wpos.size());
          weld[i] = (int)wpos.size();
          wpos.push_back(p);
        } else {
          weld[i] = it->second;
        }
      }
      auto corner = [&](int f, int c) { return in.t[ts + f * 3 + c] - vs; };  // local skin vertex
      // faces using another submesh's vertices take no part (kept as they are)
      std::vector<char> foreign(nf, 0);
      for (int f = 0; f < nf; ++f)
        for (int c = 0; c < 3; ++c)
          if (corner(f, c) < 0 || corner(f, c) >= vc) foreign[f] = 1;
      // faces to refine
      std::vector<char> red(nf, 0);
      for (int f = 0; f < nf; ++f) {
        if (foreign[f]) continue;
        if (bones.empty()) {
          red[f] = 1;
        } else {
          for (int c = 0; c < 3; ++c)
            if (weightOn(in.v[vs + corner(f, c)], bones) >= 0.25f) red[f] = 1;
        }
      }
      // edges of the welded mesh
      std::unordered_map<uint64_t, Edge> edges;
      edges.reserve(nf * 2);
      std::vector<char> degenerate(nf, 0);
      for (int f = 0; f < nf; ++f) {
        if (foreign[f]) {
          degenerate[f] = 1;  // handled like a degenerate face: copied as it is
          continue;
        }
        int w0 = weld[corner(f, 0)], w1 = weld[corner(f, 1)], w2 = weld[corner(f, 2)];
        if (w0 == w1 || w1 == w2 || w2 == w0) {
          degenerate[f] = 1;
          red[f] = 0;
          continue;
        }
        for (int c = 0; c < 3; ++c) {
          Edge& e = edges[ekey(weld[corner(f, c)], weld[corner(f, (c + 1) % 3)])];
          if (e.nf < 2) e.f[e.nf] = f;
          ++e.nf;
        }
      }
      auto edgeOf = [&](int f, int c) -> Edge& { return edges[ekey(weld[corner(f, c)], weld[corner(f, (c + 1) % 3)])]; };
      for (int f = 0; f < nf; ++f)
        if (red[f])
          for (int c = 0; c < 3; ++c) edgeOf(f, c).split = true;
      // closure: two split edges make a face red
      for (bool changed = true; changed;) {
        changed = false;
        for (int f = 0; f < nf; ++f) {
          if (red[f] || degenerate[f]) continue;
          int n = 0;
          for (int c = 0; c < 3; ++c) n += edgeOf(f, c).split ? 1 : 0;
          if (n >= 2) {
            red[f] = 1;
            changed = true;
            for (int c = 0; c < 3; ++c) edgeOf(f, c).split = true;
          }
        }
      }
      for (int f = 0; f < nf; ++f) redFaces += red[f];
      // smoothed positions of the original (welded) vertices
      std::vector<V3> newW = wpos;
      if (smooth) {
        size_t nw = wpos.size();
        std::vector<char> allRed(nw, 1), touched(nw, 0);
        for (int f = 0; f < nf; ++f) {
          if (degenerate[f]) continue;
          for (int c = 0; c < 3; ++c) {
            int w = weld[corner(f, c)];
            touched[w] = 1;
            if (!red[f]) allRed[w] = 0;
          }
        }
        std::vector<std::vector<int>> nbr(nw), bnd(nw);
        std::vector<char> nonManifold(nw, 0);
        for (auto& kv : edges) {
          int a = (int)(kv.first >> 32), b = (int)(uint32_t)kv.first;
          nbr[a].push_back(b), nbr[b].push_back(a);
          if (kv.second.nf == 1) bnd[a].push_back(b), bnd[b].push_back(a);
          if (kv.second.nf > 2) nonManifold[a] = nonManifold[b] = 1;
        }
        for (size_t w = 0; w < nw; ++w) {
          if (!touched[w] || !allRed[w] || nonManifold[w]) continue;
          if (bnd[w].empty()) {
            int n = (int)nbr[w].size();
            if (n < 3) continue;
            float beta = n == 3 ? 3.0f / 16.0f : 3.0f / (8.0f * n);
            V3 sum{0, 0, 0};
            for (int b : nbr[w]) sum = sum + wpos[b];
            newW[w] = wpos[w] * (1.0f - n * beta) + sum * beta;
          }
          // border vertices stay put: they meet the neighbouring geoset (arms, gloves, sleeves), which would crack
        }
      }
      // output: the original vertices (moved), then one new vertex per split edge and side
      for (int i = 0; i < vc; ++i) {
        Vtx x = in.v[vs + i];
        setPos(x, newW[weld[i]]);
        out.v.push_back(x);
      }
      std::unordered_map<uint64_t, int> mid;  // skin vertex pair -> local index
      auto midpoint = [&](int f, int c) -> int {
        int la = corner(f, c), lb = corner(f, (c + 1) % 3);
        uint64_t k = ekey(la, lb);
        auto it = mid.find(k);
        if (it != mid.end()) return it->second;
        const Vtx &a = in.v[vs + la], &b = in.v[vs + lb];
        Edge& e = edgeOf(f, c);
        V3 P = (pos(a) + pos(b)) * 0.5f;
        if (smooth && e.nf == 2 && red[e.f[0]] && red[e.f[1]]) {
          int wa = weld[la], wb = weld[lb];
          V3 opp{0, 0, 0};
          for (int s = 0; s < 2; ++s)
            for (int cc = 0; cc < 3; ++cc) {
              int w = weld[corner(e.f[s], cc)];
              if (w != wa && w != wb) opp = opp + wpos[w];
            }
          P = (wpos[wa] + wpos[wb]) * 0.375f + opp * 0.125f;
        }
        Vtx x;
        setPos(x, P);
        V3 n = norm(V3{a.n[0] + b.n[0], a.n[1] + b.n[1], a.n[2] + b.n[2]});
        x.n[0] = n.x, x.n[1] = n.y, x.n[2] = n.z;
        for (int k = 0; k < 2; ++k) x.uv[k] = (a.uv[k] + b.uv[k]) * 0.5f, x.uv2[k] = (a.uv2[k] + b.uv2[k]) * 0.5f;
        blendWeights(a, b, x, maxInf);
        x.made = 1;
        int idx = (int)(out.v.size() - newVs);
        out.v.push_back(x);
        mid.emplace(k, idx);
        return idx;
      };
      auto emit = [&](int a, int b, int c) {
        tt.push_back((int32_t)(newVs + a));
        tt.push_back((int32_t)(newVs + b));
        tt.push_back((int32_t)(newVs + c));
      };
      for (int f = 0; f < nf; ++f) {
        int c0 = corner(f, 0), c1 = corner(f, 1), c2 = corner(f, 2);
        if (degenerate[f]) {
          for (int c = 0; c < 3; ++c) tt.push_back(ref(in.t[ts + f * 3 + c]));
        } else if (red[f]) {
          int m01 = midpoint(f, 0), m12 = midpoint(f, 1), m20 = midpoint(f, 2);
          emit(c0, m01, m20);
          emit(m01, c1, m12);
          emit(m20, m12, c2);
          emit(m01, m12, m20);
        } else {
          int sc = -1;
          for (int c = 0; c < 3; ++c)
            if (edgeOf(f, c).split) sc = c;
          if (sc < 0) {
            emit(c0, c1, c2);
          } else {
            int ci = corner(f, sc), cj = corner(f, (sc + 1) % 3), ck = corner(f, (sc + 2) % 3);
            int m = midpoint(f, sc);
            emit(ci, m, ck);
            emit(m, cj, ck);
          }
        }
      }
    }
    Sub& o = out.s[si];
    size_t nvc = out.v.size() - newVs, ntc = tt.size() - newTs;
    if (newVs + nvc > 65536 || newTs > 65535 || nvc > 65535 || ntc > 65535) return false;
    o.set(4, newVs);
    o.set(6, nvc);
    o.set(8, newTs);
    o.set(0xA, ntc);
  }
  if (out.v.size() > 65535) return false;
  // resolve the references to old indices: the original vertices keep their order inside their submesh
  out.t.resize(tt.size());
  for (size_t i = 0; i < tt.size(); ++i) {
    int32_t x = tt[i];
    if (x & kOld) {
      int old = x & 0x7FFFFFFF;
      int so = old < (int)owner.size() ? owner[old] : -1;
      x = so < 0 ? 0 : (int32_t)(newStart[so] + (old - in.s[so].vStart()));
    }
    out.t[i] = (uint16_t)x;
  }
  return true;
}

// ---------------------------------------------------------------- applied meshes
struct Applied {
  uintptr_t shared = 0, hdr = 0;
  uint32_t origCount = 0;
  uintptr_t origVerts = 0, origSkin = 0;
  std::vector<uint8_t> orig158;
  std::vector<uint8_t> verts;  // header vertex array: the originals, then ours
  std::vector<uint16_t> vlist, tris;
  std::vector<uint32_t> props;
  std::vector<uint8_t> subs;
  std::vector<char> isNew;  // per skin vertex
  uint8_t skin[kSkinSize] = {}, skinWas[kSkinSize] = {};  // written over the client's own profile; its old contents
  std::string sig, info;
  bool active = false;
  size_t bytes = 0;        // our arrays
  uint32_t trisAdded = 0;
};

std::map<uintptr_t, std::unique_ptr<Applied>> g_applied;  // by CM2Shared
std::map<uintptr_t, std::string> g_failed;                // signature that could not be applied, by CM2Shared
DWORD g_lastTick = 0;

typedef void(__fastcall* FreeBuffersFn)(uintptr_t shared, void* edx);
const auto pFreeBuffers = reinterpret_cast<FreeBuffersFn>(0x71DFF0);  // thiscall CM2Shared::FreeBuffers

const cfg::DetailRule* ruleFor(const std::string& path) {
  if (!cfg::v.detail || !cfg::v.enabled) return nullptr;
  for (const cfg::DetailRule& r : cfg::v.details) {
    if (!r.enabled || r.level <= 0) continue;
    for (const auto& m : r.models)
      if (models::contains(path, m)) return &r;
  }
  return nullptr;
}

std::string signature(const cfg::DetailRule* r) {
  if (!r) return std::string();
  return std::to_string(r->level) + (r->smooth ? "s" : "f") + (r->children ? "c" : "") + "|" + cfg::joinInts(r->bones) +
         "|" + cfg::joinInts(r->geosets);
}

void restore(Applied& a) {
  if (!a.active) return;
  models::lock();
  memcpy(reinterpret_cast<void*>(a.hdr + m2::HdrVertexCount), &a.origCount, 4);
  memcpy(reinterpret_cast<void*>(a.hdr + m2::HdrVertices), &a.origVerts, 4);
  memcpy(reinterpret_cast<void*>(a.origSkin), a.skinWas, kSkinSize);
  uintptr_t copy = rd<uintptr_t>(a.shared + 0x158);
  if (validPtr(copy) && !a.orig158.empty()) memcpy(reinterpret_cast<void*>(copy), a.orig158.data(), a.orig158.size());
  a.active = false;
  models::unlock();
  pFreeBuffers(a.shared, nullptr);
  PX_LOG("detail: restored %p", (void*)a.shared);
}

bool build(const models::TypeRef& t, const cfg::DetailRule& r, Applied& a) {
  uintptr_t skin = rd<uintptr_t>(t.shared + 0x138);
  Mesh m;
  if (!validPtr(skin) || !loadSafe(t.hdr, skin, m)) {
    a.info = "could not read the mesh";
    return false;
  }
  size_t nS = m.s.size();
  // bones to refine around (with descendants)
  std::vector<char> bones;
  if (!r.bones.empty()) {
    bones.assign(t.parent.size(), 0);
    for (int b : r.bones)
      if (b >= 0 && b < (int)bones.size()) bones[b] = 1;
    if (r.children)
      for (size_t i = 0; i < t.parent.size(); ++i)
        for (int p = t.parent[i], guard = 0; p >= 0 && p < (int)t.parent.size() && guard < 256; p = t.parent[p], ++guard)
          if (bones[p]) {
            bones[i] = 1;
            break;
          }
  }
  // geosets that take part; whole-model rules keep within the budget, body (id 0) first
  std::vector<char> refine(nS, 0);
  for (size_t i = 0; i < nS; ++i)
    refine[i] = r.geosets.empty() || std::find(r.geosets.begin(), r.geosets.end(), (int)m.s[i].id()) != r.geosets.end();
  int skipped = 0;
  if (r.bones.empty()) {
    size_t grow = (size_t)1 << (2 * r.level);  // 4 or 16 times the triangles
    size_t tris = m.t.size(), verts = m.v.size();
    std::vector<size_t> order;
    for (size_t i = 0; i < nS; ++i)
      if (refine[i]) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](size_t x, size_t y) { return (m.s[x].id() == 0) > (m.s[y].id() == 0); });
    std::fill(refine.begin(), refine.end(), 0);
    for (size_t i : order) {
      size_t t3 = m.s[i].tCount(), vc = m.s[i].vCount();
      if (tris + t3 * (grow - 1) <= 64000 && verts + vc * (grow - 1) <= 64000) {
        refine[i] = 1;
        tris += t3 * (grow - 1);
        verts += vc * (grow - 1);
      } else {
        ++skipped;
      }
    }
  }
  Mesh cur = m, next;
  int red = 0;
  for (int lvl = 0; lvl < r.level; ++lvl) {
    if (!subdivide(cur, refine, bones, r.smooth, next, red)) {
      a.info = "too big for the model's 16-bit offsets at level " + std::to_string(lvl + 1);
      return false;
    }
    cur.v.swap(next.v);
    cur.t.swap(next.t);
    cur.s.swap(next.s);
  }
  // pack it the way the client reads it
  a.shared = t.shared;
  a.hdr = t.hdr;
  a.origCount = rd<uint32_t>(t.hdr + m2::HdrVertexCount);
  a.origVerts = rd<uintptr_t>(t.hdr + m2::HdrVertices);
  a.origSkin = skin;
  if ((size_t)a.origCount + cur.v.size() > 65535) {
    a.info = "too many vertices";
    return false;
  }
  a.verts.resize(((size_t)a.origCount + cur.v.size()) * m2::VertexSize);
  memcpy(a.verts.data(), reinterpret_cast<const void*>(a.origVerts), (size_t)a.origCount * m2::VertexSize);
  a.vlist.resize(cur.v.size());
  a.props.resize(cur.v.size());
  for (size_t i = 0; i < cur.v.size(); ++i) {
    const Vtx& x = cur.v[i];
    uint8_t* d = a.verts.data() + ((size_t)a.origCount + i) * m2::VertexSize;
    memcpy(d, x.p, 12);
    memcpy(d + 12, x.w, 4);
    memcpy(d + 16, x.gb, 4);
    memcpy(d + 20, x.n, 12);
    memcpy(d + 32, x.uv, 8);
    memcpy(d + 40, x.uv2, 8);
    a.vlist[i] = (uint16_t)(a.origCount + i);
    a.isNew.push_back((char)x.made);
    memcpy(&a.props[i], x.pal, 4);
  }
  a.tris = cur.t;
  a.subs.resize(nS * 0x20);
  memcpy(a.subs.data(), cur.s.data(), nS * 0x20);
  memcpy(a.skin, reinterpret_cast<const void*>(skin), kSkinSize);
  memcpy(a.skinWas, a.skin, kSkinSize);
  uint32_t nv = (uint32_t)cur.v.size(), nt = (uint32_t)cur.t.size();
  uintptr_t pv = (uintptr_t)a.vlist.data(), pt = (uintptr_t)a.tris.data(), pp = (uintptr_t)a.props.data(),
            ps = (uintptr_t)a.subs.data();
  memcpy(a.skin + 0x00, &nv, 4);
  memcpy(a.skin + 0x04, &pv, 4);
  memcpy(a.skin + 0x08, &nt, 4);
  memcpy(a.skin + 0x0C, &pt, 4);
  memcpy(a.skin + 0x10, &nv, 4);
  memcpy(a.skin + 0x14, &pp, 4);
  memcpy(a.skin + 0x1C, &ps, 4);
  a.bytes = a.verts.size() + a.vlist.size() * 2 + a.tris.size() * 2 + a.props.size() * 4 + a.subs.size();
  a.trisAdded = nt / 3 - (uint32_t)(m.t.size() / 3);
  char b[260];
  snprintf(b, sizeof b, "level %d%s: %u -> %u vertices, %u -> %u triangles, %u KB, %d faces refined last level%s", r.level,
           r.smooth ? " smooth" : " split", (unsigned)m.v.size(), nv, (unsigned)m.t.size() / 3, nt / 3,
           (unsigned)((a.bytes + 1023) / 1024), red,
           skipped ? (", " + std::to_string(skipped) + " geosets left out (budget)").c_str() : "");
  a.info = b;
  return true;
}

void apply(Applied& a) {
  models::lock();
  uintptr_t copy = rd<uintptr_t>(a.shared + 0x158);
  a.orig158.assign(a.subs.size(), 0);
  if (validPtr(copy)) memcpy(a.orig158.data(), reinterpret_cast<const void*>(copy), a.subs.size());
  uint32_t total = a.origCount + (uint32_t)a.vlist.size();
  uintptr_t pv = (uintptr_t)a.verts.data();
  memcpy(reinterpret_cast<void*>(a.hdr + m2::HdrVertexCount), &total, 4);
  memcpy(reinterpret_cast<void*>(a.hdr + m2::HdrVertices), &pv, 4);
  // Overwrite the profile in place; do not point CM2Shared+0x138 at a copy. The client compares that pointer with the
  // file's first profile (0x70EDCB): when they differ, a cloned model copies the source's model+0x9C, which is null for
  // models made before the swap, and the game crashes at 0x70EE37 (any UI model frame showing the unit).
  memcpy(reinterpret_cast<void*>(a.origSkin), a.skin, kSkinSize);
  if (validPtr(copy)) memcpy(reinterpret_cast<void*>(copy), a.subs.data(), a.subs.size());
  a.active = true;
  models::unlock();
  pFreeBuffers(a.shared, nullptr);
}

}  // namespace

void tick() {
  DWORD now = GetTickCount();
  if (now - g_lastTick < 250) return;
  g_lastTick = now;
  std::vector<models::TypeRef> types;
  models::typeList(types);
  for (const models::TypeRef& t : types) {
    if (now - t.lastSeen > 2000) continue;  // only types drawn right now (so the CM2Shared is alive)
    auto it = g_applied.find(t.shared);
    if (it != g_applied.end() && it->second->hdr != t.hdr) {  // a new model type at the same address: ours is stale
      it->second->active = false;
      g_applied.erase(it);
      it = g_applied.end();
    }
    const cfg::DetailRule* r = ruleFor(t.path);
    std::string want = signature(r);
    std::string have = it != g_applied.end() && it->second->active ? it->second->sig : std::string();
    if (want == have) continue;
    auto f = g_failed.find(t.shared);
    if (f != g_failed.end() && f->second == want && !want.empty()) continue;
    // the vertex buffer must exist already: that is the vertex shader path, which rebuilds from the skin profile
    if (!want.empty() && rd<uintptr_t>(t.shared + 0x148) == 0) continue;
    if (!want.empty() && rd<uint32_t>(t.shared + 0x15C) != 1) continue;  // batched doodads: not handled
    if (it != g_applied.end()) {
      restore(*it->second);
      g_applied.erase(it);
    }
    if (want.empty()) return;  // one change per tick
    auto a = std::make_unique<Applied>();
    DWORD t0 = GetTickCount();
    if (!build(t, *r, *a)) {
      PX_LOG("detail: %s: %s", t.path.c_str(), a->info.c_str());
      g_failed[t.shared] = want;
      return;
    }
    a->sig = want;
    apply(*a);
    PX_LOG("detail: %s: %s (%u ms)", t.path.c_str(), a->info.c_str(), (unsigned)(GetTickCount() - t0));
    g_failed.erase(t.shared);
    g_applied[t.shared] = std::move(a);
    return;
  }
}

void restoreAll() {
  for (auto& kv : g_applied) restore(*kv.second);
  g_applied.clear();
}

std::string totals() {
  int n = 0;
  uint64_t tris = 0, bytes = 0;
  for (auto& kv : g_applied)
    if (kv.second->active) ++n, tris += kv.second->trisAdded, bytes += kv.second->bytes;
  char b[160];
  snprintf(b, sizeof b, "%d model type%s refined, +%llu triangles each drawn copy, %llu KB", n, n == 1 ? "" : "s",
           (unsigned long long)tris, (unsigned long long)((bytes + 1023) / 1024));
  return b;
}

const std::vector<char>* newFlags(uintptr_t shared) {
  auto it = g_applied.find(shared);
  return it != g_applied.end() && it->second->active ? &it->second->isNew : nullptr;
}

std::string report(const std::string& filter) {
  std::string f = cfg::normPath(filter);
  std::vector<models::TypeRef> types;
  models::typeList(types);
  for (const models::TypeRef& t : types) {
    if (!f.empty() && t.path.find(f) == std::string::npos) continue;
    auto it = g_applied.find(t.shared);
    if (it != g_applied.end() && it->second->active) return t.path + ": " + it->second->info;
    auto fl = g_failed.find(t.shared);
    if (fl != g_failed.end()) return t.path + ": not applied (see Physics.log)";
    return t.path + ": no mesh detail";
  }
  return "no model type matches";
}

}  // namespace px::detail
