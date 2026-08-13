#pragma once
// ---------------------------------------------------------------------------
// Voidoscope - The Void memory-based ESP
//
// Reads the game's own object graph (no DirectX-side inference). All offsets
// were reverse-engineered from GameModule.dll (this build) via RTTI + Cheat
// Engine. Resolution chain, validated live:
//
//   player  = captured live from the game: CActorPlayer's vtable (static, at
//             GameModule + kPlayerVtblRVA in .rdata) has one entry patched to
//             a thunk that records `ecx` (this) -- the game hands us the
//             player every frame it exists. No heap scanning.
//   CWorld  = [player + 0x14]
//   CScene  = [player + 0x18]
//   actors  : CActor*[] in [ [CWorld+0x68] .. [CWorld+0x6C] )
//   camera  : CScene+0xA8 -> CSceneView+0x0C -> CRootSceneView
//             eye  = float3 @ +0x50
//             basis= 3x3 packed @ +0x2C (rows: right, up, forward)
//             proj = m00 @ +0x5C, m11 @ +0x70  (clip.w = view.z)
//   actor world pos = float3 @ +0x40  (non-zero for dynamic/placed actors;
//                     static level geometry & lights read 0 -> skipped)
// ---------------------------------------------------------------------------
#include <windows.h>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cctype>
#include "imgui.h"
#include "creature_db.h"

namespace tv {

// ---- GameModule offsets ----------------------------------------------------
constexpr uintptr_t kPlayerVtblRVA = 0x24A184; // CActorPlayer vtable RVA

constexpr uintptr_t kActorWorld = 0x14; // CActor -> CWorld
constexpr uintptr_t kActorScene = 0x18; // CActor -> CScene
constexpr uintptr_t kSceneView  = 0xA8; // CScene  -> CSceneView (0 while paused)
constexpr uintptr_t kViewRoot   = 0x0C; // CSceneView -> CRootSceneView
constexpr uintptr_t kRootRot    = 0x2C; // world->view rotation, 3x3 row-major
constexpr uintptr_t kRootT      = 0x50; // world->view translation (NOT the eye)
constexpr uintptr_t kRootM00    = 0x5C; // proj x scale
constexpr uintptr_t kRootM11    = 0x70; // proj y scale
constexpr uintptr_t kWorldVecBeg = 0x68; // CWorld -> CActor*[] begin
constexpr uintptr_t kWorldVecEnd = 0x6C; // CWorld -> CActor*[] end
// Actor world position is the translation of its inline transform, but the
// offset is class-dependent (see PosOffset) -- not a single constant.

// ---- live diagnostics shown in the menu ----
struct Diag {
  bool  playerOk = false;
  bool  camOk    = false;
  int   actors   = 0;
  int   drawn    = 0;
  int   skels    = 0; // creatures whose skeleton overlay passed validation
  float eye[3]   = {0, 0, 0};
};
// Exported so Cheat Engine can watch "hook.tv_diag" live (layout: playerOk@0,
// camOk@1, actors@4, drawn@8, skels@12, eye@16).
extern "C" __declspec(dllexport) Diag tv_diag = {};
static Diag &g_diag = tv_diag;

static uintptr_t g_gmBase = 0;
static uintptr_t g_player = 0;

// SEH-guarded read: we run in-process, so pointers can be null/stale mid-frame
// (the actor vector reallocates, the scene view tears down on pause, etc.).
template <typename T>
static bool Rd(uintptr_t a, T &out) {
  if (a < 0x10000 || a >= 0x7FFF0000) return false;
  __try {
    out = *reinterpret_cast<T *>(a);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Liveness test on the captured player: world+scene resolve, the actor vector
// is sane, and its first entry is a real gm actor (vtable in GameModule). A
// merely PAUSED player passes this; a STALE pointer after a level unload fails
// it (freed slot may keep the player vtable but its scene/world are dead), so
// the ESP stays off until the game hands us the next live player.
static bool PlayerChainSane(uintptr_t p) {
  uintptr_t world, scene, beg, end, a0, vt;
  if (!Rd(p + kActorWorld, world) || world < 0x10000 || world >= 0x7FFF0000)
    return false;
  if (!Rd(p + kActorScene, scene) || scene < 0x10000 || scene >= 0x7FFF0000)
    return false;
  if (!Rd(world + kWorldVecBeg, beg) || !Rd(world + kWorldVecEnd, end))
    return false;
  // Require a NON-empty actor vector whose first entry is a real gm actor.
  // (An "empty is ok" branch let garbage where beg==end pass as a player.)
  if (end <= beg || (end - beg) > 0x100000) return false;
  if (!Rd(beg, a0) || a0 < 0x10000 || a0 >= 0x7FFF0000) return false;
  if (!Rd(a0, vt) || vt < g_gmBase || vt >= g_gmBase + 0x400000) return false;
  return true; // first actor's vtable lives in GameModule -> vector is live
}

// -- Player capture: no heap scanning. ---------------------------------------
// CActorPlayer's vtable is at a STATIC address (gm + kPlayerVtblRVA, .rdata)
// and only the player instance dispatches through it. Patch one entry with a
// thunk that records `ecx` (this) and tail-jumps to the original function; the
// game then hands us the live player pointer every frame it exists. Menu /
// global map / mid-load: no player -> the slot never fires -> the last capture
// goes stale, fails PlayerChainSane, ESP stays off. Slot 39 was probed live:
// called exactly once per frame with ecx = object base (slots 32/33/40/41 are
// equivalent fallbacks; 6/38/42/43 fire ~12x/frame; 52/71/75 get adjusted
// subobject pointers -- don't use those).
constexpr int kPlayerHookSlot = 39;

// Exported (extern "C") so Cheat Engine can watch "hook.tv_player" live.
extern "C" __declspec(dllexport) volatile uintptr_t tv_player = 0;
static void *g_origSlotFn = nullptr; // original vtable entry (thunk jmp target)
static uintptr_t g_patchedEntry = 0; // address of the patched slot (for unload)

// Signature-agnostic: preserves all registers/stack, so it works no matter
// what the slot's real convention is.
__declspec(naked) static void PlayerCaptureThunk() {
  __asm {
    mov tv_player, ecx
    jmp dword ptr [g_origSlotFn]
  }
}

static bool InstallPlayerHook() {
  if (g_patchedEntry) return true;
  if (!g_gmBase) g_gmBase = (uintptr_t)GetModuleHandleA("GameModule.dll");
  if (!g_gmBase) return false;
  uintptr_t entry = g_gmBase + kPlayerVtblRVA + kPlayerHookSlot * 4;
  DWORD old;
  if (!VirtualProtect((LPVOID)entry, 4, PAGE_READWRITE, &old)) return false;
  g_origSlotFn = *(void **)entry;
  *(void *volatile *)entry = (void *)&PlayerCaptureThunk; // atomic 4-byte swap
  VirtualProtect((LPVOID)entry, 4, old, &old);
  g_patchedEntry = entry;
  return true;
}

// MUST run before the DLL unloads or the game calls into freed thunk memory.
static void RemovePlayerHook() {
  if (!g_patchedEntry) return;
  DWORD old;
  if (VirtualProtect((LPVOID)g_patchedEntry, 4, PAGE_READWRITE, &old)) {
    *(void *volatile *)g_patchedEntry = g_origSlotFn;
    VirtualProtect((LPVOID)g_patchedEntry, 4, old, &old);
  }
  g_patchedEntry = 0;
}

static bool EnsurePlayer() {
  if (!InstallPlayerHook()) return false;
  uintptr_t p = tv_player, vt;
  if (!p || !Rd(p, vt) || vt != g_gmBase + kPlayerVtblRVA ||
      !PlayerChainSane(p)) {
    g_player = 0; // stale (level unload) or none yet (menu/global map)
    return false;
  }
  g_player = p;
  return true;
}

// The renderer stores the world->view matrix as a 3x3 rotation R (row-major;
// its COLUMNS are the camera right/up/forward axes) plus a translation T, so
// view = worldPos * R + T. T (at +0x50) is NOT the camera position -- it
// changes when you only rotate in place; the real eye is -R * T.
struct Camera {
  float R[9];   // world->view rotation (row-major)
  float T[3];   // world->view translation
  float eye[3]; // real camera world pos = -R * T (distance readout only)
  float m00, m11;
  bool ok;
};

static Camera GetCamera() {
  Camera c{};
  c.ok = false;
  uintptr_t scene, sview, root;
  if (!Rd(g_player + kActorScene, scene) || !scene) return c;
  if (!Rd(scene + kSceneView, sview) || !sview) return c;
  if (!Rd(sview + kViewRoot, root) || !root) return c;
  for (int i = 0; i < 9; i++) Rd(root + kRootRot + i * 4, c.R[i]);
  for (int i = 0; i < 3; i++) Rd(root + kRootT + i * 4, c.T[i]);
  Rd(root + kRootM00, c.m00);
  Rd(root + kRootM11, c.m11);
  if (c.m00 == 0.0f || c.m11 == 0.0f) return c;
  // real camera position = -R * T
  c.eye[0] = -(c.R[0] * c.T[0] + c.R[1] * c.T[1] + c.R[2] * c.T[2]);
  c.eye[1] = -(c.R[3] * c.T[0] + c.R[4] * c.T[1] + c.R[5] * c.T[2]);
  c.eye[2] = -(c.R[6] * c.T[0] + c.R[7] * c.T[1] + c.R[8] * c.T[2]);
  c.ok = true;
  return c;
}

// World -> screen. clip.w == view.z (proj m23 == 1), so we only need the two
// FOV scales. Returns false when the point is behind the near plane.
static bool W2S(const Camera &c, const float *p, float W, float H, ImVec2 &out,
                float &dist) {
  // Full world->view matrix multiply (row-vector): view = worldPos * R + T,
  // where R's columns are the camera axes (col0=right, col1=up, col2=forward).
  // Earlier code subtracted T as if it were the eye -- wrong, that only holds
  // when the camera is at the origin. Use the raw world position and add T.
  float vx = p[0] * c.R[0] + p[1] * c.R[3] + p[2] * c.R[6] + c.T[0];
  float vy = p[0] * c.R[1] + p[1] * c.R[4] + p[2] * c.R[7] + c.T[1];
  float vz = p[0] * c.R[2] + p[1] * c.R[5] + p[2] * c.R[8] + c.T[2]; // depth
  float dx = p[0] - c.eye[0], dy = p[1] - c.eye[1], dz = p[2] - c.eye[2];
  dist = sqrtf(dx * dx + dy * dy + dz * dz);
  if (vz < 0.05f) return false;
  out.x = ((vx * c.m00 / vz) * 0.5f + 0.5f) * W;
  out.y = (0.5f - (vy * c.m11 / vz) * 0.5f) * H;
  return true;
}

// Short actor class label from RTTI (".?AVCActorGeneric@gm@@" -> "Generic"),
// read byte-by-byte so a bad pointer can never overrun.
static bool ActorLabel(uintptr_t actor, char *out, int outsz) {
  uintptr_t vt, col, td;
  if (!Rd(actor, vt) || !Rd(vt - 4, col) || !Rd(col + 0xC, td)) return false;
  char raw[80];
  int n = 0;
  for (; n < 78; n++) {
    char ch;
    if (!Rd(td + 8 + n, ch) || ch == 0) break;
    raw[n] = ch;
  }
  raw[n] = 0;
  if (n < 5 || raw[0] != '.') return false;
  const char *p = strstr(raw, "CActor");
  const char *nm = p ? p + 6 : raw + 4;
  int j = 0;
  for (; nm[j] && nm[j] != '@' && j < outsz - 1; j++) out[j] = nm[j];
  out[j] = 0;
  return j > 0;
}

// Every actor carries the instance name authored in the scene (e.g.
// "G2_Bench1", "G2_treeA2", "G2_Uhvat1"). It lives in an interned/ref-counted
// string object at actor+0x10:  { u32 refcount; u32 len; char chars[len+1] }.
// Verified live across all actor classes. This is the real per-object identity
// the RTTI class can't give -- the name's keyword (tree/bush/vein/...) is what
// picks a sprout out of the props. (The category->stats DB link is separate.)
constexpr uintptr_t kActorName = 0x10;
static bool ActorName(uintptr_t actor, char *out, int outsz) {
  uintptr_t s;
  if (!Rd(actor + kActorName, s) || s < 0x10000) return false;
  uint32_t len;
  if (!Rd(s + 4, len) || len == 0 || len > 63) return false; // sanity
  int j = 0;
  for (; j < (int)len && j < outsz - 1; j++) {
    char ch;
    if (!Rd(s + 8 + j, ch) || ch == 0) break;
    out[j] = ch;
  }
  out[j] = 0;
  return j > 0;
}

// -- Creature identification by skeleton fingerprint. ------------------------
// A CActorBAnim's skeleton bone-descriptor array is at actor+0xB4: records of
// 0x38 bytes {name node*, u32 parentIdx, float bindPose[12]}, where the name
// node is the same interned-string layout as actor+0x10 ({refcount, len,
// chars}). The walk self-terminates on the tree-order rule (root parent ==
// 0xFFFFFFFF, then parent < index) -- verified live: shatun stops at exactly
// 40 bones, ushan at 116, names match Properties/Actors/*.xml short Name
// attrs. (Bone count, FNV-1a over the names) is baked per creature in the
// generated creature_db.h; this is the per-actor type ID the navmesh name
// could not give (navmesh != creature).
constexpr uintptr_t kBAnimSkel = 0xB4;

static const CreatureSig *LookupCreature(uintptr_t actor) {
  uintptr_t arr;
  if (!Rd(actor + kBAnimSkel, arr) || arr < 0x10000) return nullptr;
  uint32_t hash = 2166136261u;
  int k = 0;
  for (; k < 600; k++) {
    uintptr_t rec = arr + k * 0x38, node;
    uint32_t parent, len;
    if (!Rd(rec, node) || node < 0x10000) break;
    if (!Rd(rec + 4, parent)) break;
    if (k == 0 ? parent != 0xFFFFFFFF : parent >= (uint32_t)k) break;
    if (!Rd(node + 4, len) || len > 63) break;
    for (uint32_t i = 0; i < len; i++) {
      char ch;
      if (!Rd(node + 8 + i, ch) || ch == 0) return nullptr;
      hash = (hash ^ (uint8_t)ch) * 16777619u;
    }
    hash = (hash ^ (uint8_t)'\n') * 16777619u;
  }
  if (k == 0) return nullptr;
  for (const auto &e : kCreatureDb)
    if (e.hash == hash && e.bones == k) return &e;
  return nullptr;
}

// The walk reads ~100 guarded bytes per bone every lookup; cache per actor
// pointer so the per-frame cost is one array probe. Slots are reused freely
// (collision -> recompute); a level change recycles actor memory, so entries
// are revalidated by the walk anyway whenever the slot's actor changes.
static const CreatureSig *CreatureFor(uintptr_t actor) {
  struct Slot { uintptr_t actor; const CreatureSig *sig; };
  static Slot cache[256] = {};
  Slot &s = cache[(actor >> 4) & 255];
  if (s.actor != actor) {
    s.actor = actor;
    s.sig = LookupCreature(actor);
  }
  return s.sig;
}

// -- Skeletal overlay: direct read of the game's own evaluated skeleton. -----
// RE'd from GameModule's script bindings (getBoneAbsTranslation, rva 0x1D3E90,
// and the lazy evaluator, rva 0x1CF8D0). The game composes local bone
// transforms into MODEL space itself every frame -- we just read the results:
//   count = u32 [actor+0xB0]                (== fingerprint walk length)
//   descr = [actor+0xB4], stride 0x38       {name*, u32 parent, bind[12]}
//   eval  = [actor+0xB8], stride 0x88       local quat @+0x20 / trans @+0x30,
//                                           model R(3x3) @+0x40, T @+0x64
//   world = (modelT * scale[actor+0x44]) . R[actor+0x74] + T[actor+0x98]
//           (row-vector, same convention as the camera math)
// Self-validating: bogus layout fails the count/scale/rotation/position sanity
// checks below and the overlay is silently skipped for that actor.
constexpr uintptr_t kBoneCount = 0xB0; // CActorBAnim -> bone count
constexpr uintptr_t kBAnimEval = 0xB8; // -> evaluated bone records
constexpr uintptr_t kSkelScale = 0x44; // uniform model scale (float)
constexpr uintptr_t kSkelR     = 0x74; // model->world rotation, 3x3 row-major
constexpr uintptr_t kSkelT     = 0x98; // model->world translation
constexpr int kMaxBones = 512;

static int ReadBoneWorld(uintptr_t actor, const float *apos,
                         float (*out)[3], uint32_t *parents, int maxB) {
  uint32_t count;
  uintptr_t descr, eval;
  if (!Rd(actor + kBoneCount, count) || count < 2 || count > (uint32_t)maxB)
    return 0;
  if (!Rd(actor + kBAnimSkel, descr) || descr < 0x10000) return 0;
  if (!Rd(actor + kBAnimEval, eval) || eval < 0x10000) return 0;
  float s, R[9], T[3];
  if (!Rd(actor + kSkelScale, s) || !(s > 0.0001f && s < 1000.0f)) return 0;
  for (int i = 0; i < 9; i++)
    if (!Rd(actor + kSkelR + i * 4, R[i])) return 0;
  for (int i = 0; i < 3; i++)
    if (!Rd(actor + kSkelT + i * 4, T[i])) return 0;
  // rows of R must be near unit length (pure rotation; scale lives at +0x44)
  for (int r = 0; r < 3; r++) {
    float l = R[r*3]*R[r*3] + R[r*3+1]*R[r*3+1] + R[r*3+2]*R[r*3+2];
    if (l < 0.25f || l > 4.0f) return 0;
  }
  // world translation must sit near the actor's known position
  float dx = T[0]-apos[0], dy = T[1]-apos[1], dz = T[2]-apos[2];
  if (dx*dx + dy*dy + dz*dz > 25.0f * 25.0f) return 0;
  int n = (int)count;
  for (int k = 0; k < n; k++) {
    uint32_t par;
    float m[3];
    if (!Rd(descr + k * 0x38 + 4, par)) return 0;
    if (k == 0 ? par != 0xFFFFFFFF : par >= (uint32_t)k) return 0; // tree order
    uintptr_t rec = eval + k * 0x88 + 0x64;
    if (!Rd(rec, m[0]) || !Rd(rec + 4, m[1]) || !Rd(rec + 8, m[2])) return 0;
    parents[k] = par;
    for (int i = 0; i < 3; i++)
      out[k][i] = (m[0]*s)*R[i] + (m[1]*s)*R[3+i] + (m[2]*s)*R[6+i] + T[i];
  }
  return n;
}

// Render-thread only (EndScene), so static scratch buffers are safe.
static bool DrawSkeleton(ImDrawList *dl, const Camera &cam, uintptr_t actor,
                         const float *apos, float W, float H, ImU32 col) {
  static float bw[kMaxBones][3];
  static uint32_t par[kMaxBones];
  static ImVec2 sp[kMaxBones];
  static bool vis[kMaxBones];
  int n = ReadBoneWorld(actor, apos, bw, par, kMaxBones);
  if (n < 2) return false;
  float d;
  for (int k = 0; k < n; k++) vis[k] = W2S(cam, bw[k], W, H, sp[k], d);
  for (int k = 1; k < n; k++) {
    uint32_t p = par[k];
    if (!vis[k] || !vis[p]) continue;
    dl->AddLine(sp[k], sp[p], col, 1.0f);
  }
  return true;
}

// Whether a CActorBAnim is bound to a navmesh (actor+0xA4 -> CNavLocation).
// NOTE: the nav label ("<name> - inited") is the NAVMESH name, NOT the creature
// type -- e.g. Pangolins path on the "shatun"/"ushan" navmeshes, so it mislabels
// them. We only use navmesh PRESENCE to tell a real enemy (has one) from the
// companion Sister (unnamed BAnim with none). Real creature-type ID needs the
// skeleton bone names / model (deferred -- bones carry "<Creature>_<part>").
constexpr uintptr_t kBAnimNavLoc = 0xA4; // CActorBAnim -> CNavLocation
static bool HasNavmesh(uintptr_t actor) {
  uintptr_t nav, loc;
  if (!Rd(actor + kBAnimNavLoc, nav) || nav < 0x10000) return false;
  return Rd(nav + 0x58, loc); // readable nav location -> a placed enemy
}

// Default view = the gameplay objects wanted: sprouts (CActorRigid -- verified:
// the glowing sprout under the crosshair is a Rigid) and creatures
// (CActorBAnim). Everything else is clutter unless "Show all" is on.
// Not every Rigid is a sprout (crates/trees/props are Rigid too), so classify
// by the INSTANCE NAME (actor+0x10), not the RTTI class. Dynamic Color-objects
// are named by their category (bush2, freelimfa, vein_*); static trees always
// carry the "tree"/"Bigtree" keyword. Vocab confirmed live + from Properties.vfs
// (World/plant.xml, vein.xml, monster.xml). See [[the-void-scripts-vfs-next]].
enum Kind {
  KOther = 0, KSprout, KTree, KVein, KLymph, KHeart, KCrystal, KSecret,
  KCreature, KSister
};

static bool ciHas(const char *hay, const char *needle) { // case-insensitive find
  for (; *hay; ++hay) {
    const char *h = hay, *n = needle;
    while (*n && tolower((unsigned char)*h) == tolower((unsigned char)*n)) { ++h; ++n; }
    if (!*n) return true;
  }
  return false;
}
static bool ciStarts(const char *s, const char *pre) {
  return _strnicmp(s, pre, strlen(pre)) == 0;
}
static bool ciEq(const char *a, const char *b) { return _stricmp(a, b) == 0; }

// The companion Sisters aren't always CActorBAnim (e.g. yani has no BAnim
// class), so match them by name. Exact/"<name>_" only -- loose substrings would
// snag "hole", "eli_rope", "Ava_torch" (sound categories named after areas).
static bool IsSisterName(const char *name) {
  static const char *sis[] = {"yani", "ava", "aya", "echo",
                              "eli", "ima", "ire"};
  for (const char *s : sis) {
    size_t l = strlen(s);
    if (ciStarts(name, s) && (name[l] == 0 || name[l] == '_')) return true;
  }
  return false;
}

// Classify an actor by its instance name (dynamic Color-objects are named by
// category: bush2, freelimfa, minewall_*_hole) + RTTI (enemies are BAnim).
// Order matters: creatures, then clutter exclusions, then the keyword buckets.
static Kind ClassifyActor(const char *name, const char *label) {
  if (strstr(label, "BAnim")) return KCreature; // ALL enemies are BAnim

  // clutter that would otherwise match a keyword below -> gray:
  //  g_trunk* (Trunk-map decor), *TreeEmpty*/tree_squeak_ (non-suckable trees),
  //  snd_* (sound emitters, incl. snd_tree), *driller* (hunter_06_driller_* are
  //  just level models on the ship/bridge maps, not enemies).
  if (ciStarts(name, "g_trunk") || ciHas(name, "treeempty") ||
      ciHas(name, "tree_squeak") || ciHas(name, "snd_") || ciHas(name, "driller"))
    return KOther;

  if (ciHas(name, "player_crystal")) return KCrystal; // color-collection point
  if (ciHas(name, "glotok")) return KHeart;           // collectible heart
  if (ciHas(name, "secret") || ciHas(name, "easter_egg") || ciHas(name, "teapot"))
    return KSecret;

  if (ciHas(name, "bush")) return KSprout;                          // plants
  if (ciHas(name, "minewall") || ciHas(name, "vein")) return KVein; // mine sources
  if (ciHas(name, "limfa") || ciHas(name, "lymph")) return KLymph;  // free Color
  if (ciHas(name, "tree")) return KTree;                            // any tree
  return KOther;
}

// Player-friendly label shown on the box.
static const char *KindWord(Kind k) {
  switch (k) {
    case KSprout:   return "Sprout";
    case KTree:     return "Tree";
    case KVein:     return "Vein";
    case KLymph:    return "Lymph";
    case KHeart:    return "Heart";
    case KCrystal:  return "Color Point";
    case KSecret:   return "Secret";
    case KCreature: return "Enemy";
    case KSister:   return "Sister";
    default:        return "";
  }
}

// Interactive (Color source, heart, secret or creature) = anything but KOther.
// sisterHere hides trees (can't harvest them while a Sister follows).
static bool ShouldShow(Kind k, const char *label, bool showAll,
                       bool interactiveOnly, bool sisterHere) {
  if (k == KTree && sisterHere) return false;
  if (interactiveOnly) return k != KOther;
  if (showAll) return true;
  return strstr(label, "BAnim") || strstr(label, "Generic") ||
         strstr(label, "Rigid");
}

static ImU32 ColorForKind(Kind k) {
  switch (k) {
    case KCreature: return IM_COL32(255, 50, 50, 255);   // red
    case KSprout:   return IM_COL32(90, 255, 120, 255);  // bright green
    case KTree:     return IM_COL32(60, 200, 90, 255);   // green
    case KVein:     return IM_COL32(70, 220, 220, 255);  // cyan
    case KLymph:    return IM_COL32(255, 205, 60, 255);  // gold
    case KHeart:    return IM_COL32(255, 160, 25, 255);  // amber (heart pickup)
    case KCrystal:  return IM_COL32(120, 255, 220, 255); // teal (color point)
    case KSecret:   return IM_COL32(210, 90, 255, 255);  // purple
    case KSister:   return IM_COL32(120, 200, 255, 255); // light blue (companion)
    default:        return IM_COL32(160, 160, 160, 255); // gray clutter
  }
}

// Color (Limfa) yield range, baked from data/Properties.vfs. Sprouts are named
// by their plant category (bush2, bush13...); mine sources are named like their
// vein prefab (minewall_fortD_hole). Value = LimfaFrom..LimfaTo. Enemy
// Health/Reward is NOT here -- no reliable live creature type (navmesh name
// mislabels; see [[the-void-esp-memory]]). Trees need the scene DB (deferred).
struct LimfaEntry { const char *key; short from, to; };
static const LimfaEntry kSproutLimfa[] = {
  {"bush1", 5, 16},   {"bush12", 5, 16},  {"bush13", 8, 21},  {"bush22", 5, 16},
  {"bush23", 8, 21},  {"bush2g", 16, 21}, {"bush2", 1, 3},    {"bush32", 16, 21},
  {"bush3", 16, 21},  {"bushnew12", 12, 21}, {"bushnew22", 12, 21},
  {"bushnew32", 16, 21}, {"bushnew1", 8, 20}, {"bushnew2", 8, 20},
  {"bushnew3", 12, 21}, {"bushlongpod", 5, 20},
};
static const LimfaEntry kVeinLimfa[] = {
  {"minewall_arbocliff_rockhole", 50, 150}, {"minewall_arbocliff_hole", 75, 150},
  {"minewall_zewA_hole", 64, 112}, {"minewall_zewB_hole", 64, 112},
  {"minewall_zewC_hole", 50, 100}, {"minewall_zewD_hole", 64, 128},
  {"minewall_fort_rockhole", 50, 150}, {"minewall_fortC_hole", 75, 200},
  {"minewall_fortD_hole", 75, 250},
};

// Tree instance -> MaxLimfa capacity, baked from the scene XMLs
// (re/extracted/scene_refs.json joined with World/tree.xml categories:
// tree1/tree_small 60, tree_sister 80, tree_medium 125, tree_large 175,
// tree_big 225). Only the 6 scenes that ship as XML are covered; trees in
// compiled-only .s scenes keep the plain "Tree" label.
struct TreeEntry { const char *key; short max; };
static const TreeEntry kTreeLimfa[] = {
  // trunkbright.xml
  {"G2_BigtreeA1", 225}, {"G2_BigtreeA2", 225}, {"G2_BigtreeB1", 225},
  {"G2_BigtreeC2", 225}, {"G2_BigtreeD1", 225}, {"G2_BigtreeD2", 225},
  {"G2_treeA2", 125}, {"G2_treeA3", 125}, {"G2_treeB1", 125},
  {"G2_treeC2", 125}, {"G2_treeC3", 125},
  // newgame.xml
  {"P_FoggyRoots_TreeBent1", 60}, {"P_FoggyRoots_TreeBent2", 60},
  {"P_FoggyRoots_TreeCandle_MID1", 60}, {"P_FoggyRoots_TreeCandle_MID2", 60},
  {"P_FoggyRoots_TreeCandle_MID3", 60}, {"P_FoggyRoots_TreeCandle_MID4", 60},
  {"P_FoggyRoots_TreeCandle_MID5", 60}, {"P_FoggyRoots_TreeCandle_MID6", 60},
  {"P_FoggyRoots_TreeDoubleUshan1", 60}, {"P_FoggyRoots_TreeDoubleUshan2", 60},
  {"P_FoggyRoots_TreeDoubleUshan3", 60},
  // bottles.xml
  {"bottles_tree1", 125}, {"bottles_tree2", 125}, {"bottles_tree3", 125},
  {"bottles_tree4", 125}, {"bottles_tree6", 125},
  // garden1.xml
  {"g1_tree1", 125}, {"g1_tree2", 125}, {"g1_tree5", 125}, {"g1_tree6", 125},
  {"g1_tree7", 125}, {"g1_tree8", 125}, {"g1_treeB1", 125}, {"g1_treeB2", 125},
  {"g1_treeB3", 125}, {"g1_treeB4", 125}, {"g1_treeB5", 125},
  // bridge_ship.xml
  {"g_bridgeship_tree1", 125}, {"g_bridgeship_tree2", 125},
  {"g_bridgeship_tree3", 125}, {"g_bridgeship_tree4", 125},
  {"g_bridgeship_tree5", 125},
  // sister.xml
  {"girl_sister_tree1", 80},
};

static bool TreeLimfa(const char *name, int &max) {
  for (const auto &e : kTreeLimfa)
    if (ciEq(name, e.key)) { max = e.max; return true; }
  return false;
}

static bool LimfaFor(const char *name, Kind k, int &from, int &to) {
  if (k == KSprout) { // exact match: bush1 is a substring of bush12/bush13
    for (const auto &e : kSproutLimfa)
      if (ciEq(name, e.key)) { from = e.from; to = e.to; return true; }
  } else if (k == KVein) { // substring: instance may carry a numeric suffix
    for (const auto &e : kVeinLimfa)
      if (ciHas(name, e.key)) { from = e.from; to = e.to; return true; }
  }
  return false;
}

// Actor world position. The source is class-dependent (no single universal
// offset -- verified live across every class in a loaded scene):
//   Generic (scripted objects) : inline transform translation @ actor+0x40
//   BAnim   (animated creatures): inline transform translation @ actor+0x60
//   Rigid   (props / sprouts)   : render node world matrix.
//     A Rigid's transform is owned by physics, so actor+0x40 is a
//     CPhysActor* (not floats) and actor+0x84 is a broken LOCAL transform.
//     The authoritative WORLD position is the translation of the final
//     draw matrix in its render geometry node: [actor+0x3C]+0x80.
//     (actor+0x3C -> renderer::CGeometryRigid; +0x5C is a 3x3 rotation,
//      +0x80/+0x84/+0x88 the world x/y/z.) Verified on multiple Rigids.
// Returns false for classes we haven't mapped, or an all-zero (uninit) pos.
constexpr uintptr_t kActorRenderNode = 0x3C; // CActor -> renderer::CGeometry*
constexpr uintptr_t kRenderNodePos   = 0x80; // world matrix translation (xyz)

static bool ReadActorPos(uintptr_t actor, const char *label, float *pos) {
  uintptr_t src;
  if (strstr(label, "Rigid")) {
    if (!Rd(actor + kActorRenderNode, src) || !src) return false;
    src += kRenderNodePos;
  } else if (strstr(label, "BAnim")) {
    src = actor + 0x60;
  } else if (strstr(label, "Generic")) {
    src = actor + 0x40;
  } else {
    return false;
  }
  if (!Rd(src, pos[0]) || !Rd(src + 4, pos[1]) || !Rd(src + 8, pos[2]))
    return false;
  return !(pos[0] == 0.0f && pos[1] == 0.0f && pos[2] == 0.0f);
}

static void RenderEsp(ImDrawList *dl, float W, float H, bool showAll,
                      bool interactiveOnly, bool skeleton) {
  g_diag = Diag{};
  if (!EnsurePlayer()) return;
  g_diag.playerOk = true;

  Camera cam = GetCamera();
  g_diag.camOk = cam.ok;
  if (!cam.ok) return; // paused / no scene view -> nothing to project
  g_diag.eye[0] = cam.eye[0];
  g_diag.eye[1] = cam.eye[1];
  g_diag.eye[2] = cam.eye[2];

  uintptr_t world, beg, end;
  if (!Rd(g_player + kActorWorld, world) || !world) return;
  if (!Rd(world + kWorldVecBeg, beg) || !Rd(world + kWorldVecEnd, end)) return;
  if (beg == 0 || end <= beg || (end - beg) > 0x100000) return; // sanity
  int n = (int)((end - beg) / 4);
  g_diag.actors = n;
  if (n > 8192) n = 8192;

  // A Sister in the scene makes trees non-harvestable -> hide them. The
  // companion herself is an unnamed BAnim, but a Sister location is saturated
  // with "sister_*" objects (sister_tree_*, girl_sister_*, PointLightSister),
  // so detect the scene by that keyword (plus the named-companion roster for
  // other maps). Cheap name-only pre-pass, before we draw anything.
  bool sisterHere = false;
  for (int i = 0; i < n && !sisterHere; i++) {
    uintptr_t a;
    char sn[64];
    if (Rd(beg + i * 4, a) && a && ActorName(a, sn, sizeof(sn)) &&
        (ciHas(sn, "sister") || IsSisterName(sn)))
      sisterHere = true;
  }

  for (int i = 0; i < n; i++) {
    uintptr_t actor;
    if (!Rd(beg + i * 4, actor) || !actor) continue;

    char label[40];
    if (!ActorLabel(actor, label, sizeof(label))) continue;
    char name[64];
    bool hasName = ActorName(actor, name, sizeof(name));
    Kind kind = ClassifyActor(hasName ? name : "", label);
    // BAnim: identify the actual creature from its skeleton fingerprint
    // (type + stats; sisters/girls are friendly). Fallback for unknown
    // skeletons: in a Sister location an unnamed, navmesh-less BAnim is the
    // companion Sister -- real enemies are placed on a navmesh.
    const CreatureSig *sig = nullptr;
    if (kind == KCreature) {
      sig = CreatureFor(actor);
      if (sig ? sig->sister : (sisterHere && !HasNavmesh(actor)))
        kind = KSister;
    }
    if (!ShouldShow(kind, label, showAll, interactiveOnly, sisterHere)) continue;

    float pos[3];
    if (!ReadActorPos(actor, label, pos)) continue;

    ImVec2 sp;
    float dist;
    if (!W2S(cam, pos, W, H, sp, dist)) continue;
    if (sp.x < -64 || sp.x > W + 64 || sp.y < -64 || sp.y > H + 64) continue;

    ImU32 col = ColorForKind(kind);
    if (skeleton && (kind == KCreature || kind == KSister) &&
        DrawSkeleton(dl, cam, actor, pos, W, H, (col & 0x00FFFFFF) | 0xB4000000))
      g_diag.skels++;
    float half = 300.0f / (dist + 1.0f);
    if (half < 4.0f) half = 4.0f;
    if (half > 40.0f) half = 40.0f;

    dl->AddRect(ImVec2(sp.x - half, sp.y - half),
                ImVec2(sp.x + half, sp.y + half), col, 0.0f, 0, 1.6f);
    dl->AddRectFilled(ImVec2(sp.x - 1.5f, sp.y - 1.5f),
                      ImVec2(sp.x + 1.5f, sp.y + 1.5f), col);
    const char *kw = KindWord(kind);
    char buf[96];
    int lf, lt;
    if (sig && sig->hp) // identified creature with stats (hp + Color reward)
      _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s %dhp %d-%dL  %.0f",
                  sig->name, sig->hp, sig->lmin, sig->lmax, dist);
    else if (sig && sig->lmax) // ambient critter: Color yield only
      _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s %d-%dL  %.0f", sig->name,
                  sig->lmin, sig->lmax, dist);
    else if (sig) // identified, no stats (hunters, sisters, props)
      _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s  %.0f", sig->name, dist);
    else if (kind == KTree && hasName && TreeLimfa(name, lf)) // tree capacity
      _snprintf_s(buf, sizeof(buf), _TRUNCATE, "Tree %dL  %.0f", lf, dist);
    else if (kw[0] && hasName && LimfaFor(name, kind, lf, lt)) // Color yield
      _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s %d-%d  %.0f", kw, lf, lt, dist);
    else if (kw[0]) // classified -> friendly category (Tree/Heart/Enemy/Sister)
      _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s  %.0f", kw, dist);
    else // KOther (only visible in show-all): raw name/class for debugging
      _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s  %.0f", hasName ? name : label,
                  dist);
    dl->AddText(ImVec2(sp.x + half + 3.0f, sp.y - 7.0f), col, buf);
    g_diag.drawn++;
  }
}

} // namespace tv
