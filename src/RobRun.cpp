// ============================================================
//  ROB RUN — external cheat  |  ESP / aim lock / aimbot / freecam
//  Auto-resolves classes+fields. No offsets, no Cheat Engine.
//  Build x64 Release. Run as admin. INSERT = menu.
// ============================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <DirectXMath.h>
#include <vector>
#include <array>
#include <string>
#include <thread>
#include <mutex>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstdint>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "d3dcompiler.lib")

using namespace DirectX;
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

// ---------------- Il2Cpp layout (stable) ----------------
constexpr uintptr_t K_IMAGE = 0x00;
constexpr uintptr_t K_NAME  = 0x10;
constexpr uintptr_t K_NS    = 0x18;
constexpr uintptr_t K_PARENT_CAND[] = { 0x58, 0x50, 0x60 };

// ---------------- Unity Transform (stable) ----------------
constexpr uintptr_t T_POS = 0x38;
constexpr uintptr_t T_ROT = 0x44;
constexpr uintptr_t T_MAT = 0x80;

// humanoid bone indices
constexpr int B_HIPS = 0, B_CHEST = 8, B_NECK = 10, B_HEAD = 11;

struct Vec2 { float x, y; };
struct Vec3 { float x, y, z; };
struct Quat { float x, y, z, w; };
static inline Vec3 operator-(const Vec3& a, const Vec3& b) { return { a.x-b.x, a.y-b.y, a.z-b.z }; }
static inline float Len(const Vec3& v) { return std::sqrt(v.x*v.x + v.y*v.y + v.z*v.z); }

// ============================================================
//  Settings
// ============================================================
struct Settings {
    bool  esp = true, box = true, skeleton = true, name = true, health = true, dist = true, snapline = false;
    float maxDist = 400.f, skelDist = 150.f;

    bool  aim = false;
    int   aimMode = 0;          // 0 = lock (soft), 1 = aimbot (snap)
    int   aimKey = VK_RBUTTON;
    int   aimBone = B_HEAD;
    float fovRadius = 130.f;
    float smooth = 9.f;

    bool  freecam = false;
    float camSpeed = 14.f;
    bool  menu = true;
};
static Settings cfg;

struct ClassNames {
    std::string player    = "PlayerBattleModel";
    std::string camera    = "Camera";
    std::string renderer  = "SkinnedMeshRenderer";
    std::string health    = "health";
    std::string maxHealth = "maxHealth";
    std::string name      = "name";
    std::string transform = "transform";
    std::string bones     = "m_Bones";
} cn;

// ============================================================
//  Memory
// ============================================================
struct Region { uintptr_t base; size_t size; };

class Memory {
public:
    HANDLE h = nullptr;
    DWORD  pid = 0;
    std::vector<Region> regs;
    uintptr_t modBase = 0, modEnd = 0;

    bool Attach(const wchar_t* proc) {
        pid = FindPid(proc);
        if (!pid) return false;
        h = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION, FALSE, pid);
        return h != nullptr;
    }
    template <typename T> T Read(uintptr_t a) {
        T v{}; if (!h || !a) return v;
        SIZE_T g = 0; ReadProcessMemory(h, (LPCVOID)a, &v, sizeof(T), &g); return v;
    }
    template <typename T> bool Write(uintptr_t a, const T& v) {
        if (!h || !a) return false;
        SIZE_T d = 0; return WriteProcessMemory(h, (LPVOID)a, &v, sizeof(T), &d) && d == sizeof(T);
    }
    bool ReadBuf(uintptr_t a, void* b, size_t n) {
        if (!h || !a) return false;
        SIZE_T g = 0; return ReadProcessMemory(h, (LPCVOID)a, b, n, &g) && g == n;
    }
    std::string ReadCStr(uintptr_t a, size_t max = 64) {
        if (!a) return {};
        char b[65]{};
        if (!ReadBuf(a, b, max)) return {};
        b[max] = 0; return std::string(b);
    }
    bool InModule(uintptr_t p) { return modBase && p >= modBase && p < modEnd; }

    bool BuildRegions() {
        regs.clear();
        uintptr_t a = 0;
        MEMORY_BASIC_INFORMATION mbi{};
        while (VirtualQueryEx(h, (LPCVOID)a, &mbi, sizeof(mbi))) {
            bool ok = mbi.State == MEM_COMMIT
                && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))
                && (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY));
            if (ok && mbi.Type != MEM_FREE)
                regs.push_back({ (uintptr_t)mbi.BaseAddress, mbi.RegionSize });
            uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
            if (next <= a) break;
            a = next;
        }
        return !regs.empty();
    }

    uintptr_t ModuleBase(const wchar_t* name) {
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (s == INVALID_HANDLE_VALUE) return 0;
        MODULEENTRY32W me{ sizeof(me) };
        uintptr_t b = 0;
        if (Module32FirstW(s, &me)) do {
            if (!_wcsicmp(me.szModule, name)) {
                b = (uintptr_t)me.modBaseAddr;
                modBase = b; modEnd = b + me.modBaseSize;
                break;
            }
        } while (Module32NextW(s, &me));
        CloseHandle(s);
        return b;
    }

    std::vector<uintptr_t> FindString(const std::string& s, size_t maxHits = 24) {
        std::vector<uintptr_t> hits;
        const size_t CH = 1 << 22;
        std::vector<uint8_t> buf(CH + 64);
        for (auto& r : regs) {
            for (size_t off = 0; off < r.size; off += CH) {
                size_t n = std::min(CH, r.size - off);
                if (!ReadBuf(r.base + off, buf.data(), n)) continue;
                for (size_t i = 0; i + s.size() < n; ++i)
                    if (buf[i] == (uint8_t)s[0] && !memcmp(&buf[i], s.data(), s.size()) && !buf[i + s.size()]) {
                        hits.push_back(r.base + off + i);
                        if (hits.size() >= maxHits) return hits;
                    }
            }
        }
        return hits;
    }

    std::vector<uintptr_t> FindQword(uint64_t val, size_t maxHits = 512) {
        std::vector<uintptr_t> hits;
        const size_t CH = 1 << 22;
        std::vector<uint8_t> buf(CH + 8);
        for (auto& r : regs) {
            for (size_t off = 0; off < r.size; off += CH) {
                size_t n = std::min(CH, r.size - off);
                if (!ReadBuf(r.base + off, buf.data(), n)) continue;
                for (size_t i = 0; i + 8 <= n; i += 8) {
                    uint64_t v; memcpy(&v, buf.data() + i, 8);
                    if (v == val) { hits.push_back(r.base + off + i); if (hits.size() >= maxHits) return hits; }
                }
            }
        }
        return hits;
    }
private:
    DWORD FindPid(const wchar_t* p) {
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (s == INVALID_HANDLE_VALUE) return 0;
        PROCESSENTRY32W pe{ sizeof(pe) };
        DWORD out = 0;
        if (Process32FirstW(s, &pe)) do {
            if (!_wcsicmp(pe.szExeFile, p)) { out = pe.th32ProcessID; break; }
        } while (Process32NextW(s, &pe));
        CloseHandle(s);
        return out;
    }
};
static Memory mem;

// ============================================================
//  Auto resolver
// ============================================================
struct FieldTable { uintptr_t ptr = 0; size_t stride = 0; };

static uintptr_t FindKlass(const std::string& name)
{
    for (uintptr_t s : mem.FindString(name, 24)) {
        for (uintptr_t k : mem.FindQword(s, 256)) {
            if (mem.Read<uintptr_t>(k + K_NAME) != s) continue;
            if (!mem.InModule(mem.Read<uintptr_t>(k + K_IMAGE))) continue;
            uintptr_t ns = mem.Read<uintptr_t>(k + K_NS);
            if (ns) { auto t = mem.ReadCStr(ns); if (t.empty() || t.size() > 64) continue; }
            return k;
        }
    }
    return 0;
}

static bool FindFieldTable(uintptr_t klass, FieldTable& out)
{
    for (uintptr_t off = 0x60; off <= 0x150; off += 8) {
        uintptr_t p = mem.Read<uintptr_t>(klass + off);
        if (!p) continue;
        for (size_t stride : { (size_t)0x18, (size_t)0x20, (size_t)0x28 }) {
            int score = 0;
            for (int i = 0; i < 4; ++i) {
                auto n = mem.ReadCStr(mem.Read<uintptr_t>(p + i * stride));
                if (n.size() >= 1 && n.size() <= 48 && isalpha((unsigned char)n[0])) score++;
            }
            if (score >= 2) { out = { p, stride }; return true; }
        }
    }
    return false;
}

static uintptr_t ParentOf(uintptr_t klass)
{
    for (uintptr_t off : K_PARENT_CAND) {
        uintptr_t p = mem.Read<uintptr_t>(klass + off);
        if (!p) continue;
        auto n = mem.ReadCStr(mem.Read<uintptr_t>(p + K_NAME));
        if (!n.empty() && n.size() < 64) return p;
    }
    return 0;
}

template <typename F>
static uintptr_t FieldOffset(uintptr_t klass, const std::string& field, F validator)
{
    for (uintptr_t k = klass, d = 0; k && d < 8; k = ParentOf(k), ++d) {
        FieldTable ft;
        if (!FindFieldTable(k, ft)) continue;
        for (int i = 0; i < 192; ++i) {
            uintptr_t e = ft.ptr + i * ft.stride;
            auto n = mem.ReadCStr(mem.Read<uintptr_t>(e));
            if (n.empty()) break;
            if (n != field) continue;
            for (uintptr_t oo : { (uintptr_t)0x14, (uintptr_t)0x18, (uintptr_t)0x1C }) {
                uint32_t o = mem.Read<uint32_t>(e + oo);
                if (!o || o > 0x4000 || (o & 3)) continue;
                if (validator(o)) return o;
            }
        }
    }
    return 0;
}

static std::vector<uintptr_t> FindInstances(uintptr_t klass, size_t maxHits = 256)
{
    std::vector<uintptr_t> out;
    for (uintptr_t o : mem.FindQword(klass, maxHits * 3)) {
        if (mem.Read<uintptr_t>(o) != klass) continue;
        out.push_back(o);
        if (out.size() >= maxHits) break;
    }
    return out;
}

// ============================================================
//  Resolved game data
// ============================================================
struct Game {
    uintptr_t kPlayer = 0, kCamera = 0, kRenderer = 0;
    uintptr_t oHealth = 0, oMaxHealth = 0, oName = 0, oTransform = 0, oBones = 0, oCamTransform = 0, oFov = 0;
    bool ok = false;
    std::string err;
} g;

static Vec3 ReadWorldPos(uintptr_t t)
{
    if (!t) return {};
    float m[16]{};
    if (!mem.ReadBuf(t + T_MAT, m, sizeof(m))) return {};
    return { m[12], m[13], m[14] };
}

static std::string ReadUString(uintptr_t s)
{
    if (!s) return {};
    int len = mem.Read<int>(s + 0x10);
    if (len <= 0 || len > 48) return {};
    std::wstring w(len, L'\0');
    if (!mem.ReadBuf(s + 0x14, w.data(), len * 2)) return {};
    std::string r; for (wchar_t c : w) r += (c < 128 ? (char)c : '?');
    return r;
}

static bool ResolveAll()
{
    g.err.clear(); g.ok = false;

    g.kPlayer = FindKlass(cn.player);
    if (!g.kPlayer) { g.err = "class not found: " + cn.player; return false; }
    g.kCamera = FindKlass(cn.camera);
    if (!g.kCamera) { g.err = "class not found: " + cn.camera; return false; }
    g.kRenderer = FindKlass(cn.renderer);

    auto sample = FindInstances(g.kPlayer, 6);
    if (sample.empty()) { g.err = "no players — be in a match"; return false; }

    g.oTransform = FieldOffset(g.kPlayer, cn.transform, [&](uint32_t o) {
        int good = 0;
        for (uintptr_t p : sample) {
            float m[4]{};
            if (mem.ReadBuf(mem.Read<uintptr_t>(p + o) + T_MAT + 0x30, m, sizeof(m)) && std::fabs(m[0]) < 1e5f) good++;
        }
        return good >= 2;
    });
    if (!g.oTransform) { g.err = "field not found: " + cn.transform; return false; }

    g.oHealth = FieldOffset(g.kPlayer, cn.health, [&](uint32_t o) {
        int good = 0;
        for (uintptr_t p : sample) {
            float hp = mem.Read<float>(p + o);
            if (hp > 0.f && hp <= 5000.f) good++;
        }
        return good >= 2;
    });
    if (!g.oHealth) { g.err = "field not found: " + cn.health; return false; }

    g.oMaxHealth = FieldOffset(g.kPlayer, cn.maxHealth, [&](uint32_t o) {
        float v = mem.Read<float>(sample[0] + o);
        return v > 0.f && v <= 5000.f;
    });
    g.oName = FieldOffset(g.kPlayer, cn.name, [&](uint32_t o) {
        return mem.Read<int>(mem.Read<uintptr_t>(sample[0] + o) + 0x10) > 0;
    });
    if (g.kRenderer && !cn.bones.empty())
        g.oBones = FieldOffset(g.kRenderer, cn.bones, [](uint32_t o) { return o > 0; });

    g.oCamTransform = FieldOffset(g.kCamera, cn.transform, [](uint32_t o) { return o > 0; });
    if (!g.oCamTransform) { g.err = "camera transform not found"; return false; }

    g.oFov = FieldOffset(g.kCamera, "fieldOfView", [](uint32_t o) {
        auto c = FindInstances(FindKlass("Camera"), 1);
        if (c.empty()) return false;
        float f = mem.Read<float>(c[0] + o);
        return f > 10.f && f < 130.f;
    });

    g.ok = true;
    return true;
}

static uintptr_t FindComponent(uintptr_t obj, uintptr_t klass)
{
    if (!klass) return 0;
    for (uintptr_t off = 0x10; off < 0x400; off += 8) {
        uintptr_t p = mem.Read<uintptr_t>(obj + off);
        if (p && mem.Read<uintptr_t>(p) == klass) return p;
    }
    return 0;
}

// ============================================================
//  Shared state
// ============================================================
static const int SKEL[][2] = {
    {0,1},{1,2},{2,3},{3,4},{3,5},{5,6},{6,7},{3,8},{8,9},{9,10},
    {0,11},{11,12},{12,13},{0,14},{14,15},{15,16}
};

struct Entity {
    uintptr_t ptr = 0;
    Vec3  pos{};
    float hp = 0, maxhp = 100, dist = 0;
    std::string name;
    std::array<Vec3, 24> bone{};
    uint32_t boneMask = 0;
};

struct Snapshot {
    std::vector<Entity> ents;
    Vec3 camPos{}, localPos{};
    Quat camRot{ 0,0,0,1 };
    float fov = 60.f;
    bool haveCam = false, haveLocal = false;
    uintptr_t camTransform = 0;
};

static Snapshot g_snap;
static std::mutex g_mtx;
static volatile bool g_run = true;
static std::vector<uintptr_t> g_players, g_cams;

static void ReadBones(uintptr_t smr, Entity& e)
{
    if (!smr || !g.oBones) return;
    uintptr_t arr = mem.Read<uintptr_t>(smr + g.oBones);
    if (!arr) return;
    int n = std::min(mem.Read<int>(arr + 0x18), 24);
    for (int i = 0; i < n; ++i) {
        Vec3 p = ReadWorldPos(mem.Read<uintptr_t>(arr + 0x20 + i * 8));
        if (!p.x && !p.y && !p.z) continue;
        e.bone[i] = p; e.boneMask |= (1u << i);
    }
}

static void GameThread()
{
    ULONGLONG lastScan = 0;
    while (g_run) {
        Snapshot s;
        if (g.ok) {
            ULONGLONG now = GetTickCount64();
            if (now - lastScan > 400) {
                g_players = FindInstances(g.kPlayer, 256);
                g_cams    = FindInstances(g.kCamera, 8);
                lastScan = now;
            }
            g_players.erase(std::remove_if(g_players.begin(), g_players.end(),
                [](uintptr_t p) { return mem.Read<uintptr_t>(p) != g.kPlayer; }), g_players.end());

            for (uintptr_t c : g_cams) {
                uintptr_t t = mem.Read<uintptr_t>(c + g.oCamTransform);
                Vec3 pos = ReadWorldPos(t);
                if (!pos.x && !pos.y && !pos.z) continue;
                s.camTransform = t;
                s.camPos = pos;
                s.camRot = mem.Read<Quat>(t + T_ROT);
                float f = g.oFov ? mem.Read<float>(c + g.oFov) : 0.f;
                s.fov = (f > 10.f && f < 130.f) ? f : 60.f;
                s.haveCam = true;
                break;
            }

            uintptr_t local = 0; float best = FLT_MAX;
            for (uintptr_t p : g_players) {
                float d = Len(ReadWorldPos(mem.Read<uintptr_t>(p + g.oTransform)) - s.camPos);
                if (d < best) { best = d; local = p; }
            }
            if (local && best < 12.f) {
                s.haveLocal = true;
                s.localPos = ReadWorldPos(mem.Read<uintptr_t>(local + g.oTransform));
            }

            for (uintptr_t p : g_players) {
                if (p == local) continue;
                Vec3 pos = ReadWorldPos(mem.Read<uintptr_t>(p + g.oTransform));
                float d = Len(pos - s.localPos);
                if (d > cfg.maxDist) continue;

                Entity e; e.ptr = p; e.pos = pos; e.dist = d;
                e.hp = mem.Read<float>(p + g.oHealth);
                e.maxhp = g.oMaxHealth ? mem.Read<float>(p + g.oMaxHealth) : 100.f;
                if (e.maxhp <= 0.f) e.maxhp = 100.f;
                if (g.oName) e.name = ReadUString(mem.Read<uintptr_t>(p + g.oName));
                if (cfg.skeleton && d < cfg.skelDist) ReadBones(FindComponent(p, g.kRenderer), e);
                s.ents.push_back(e);
            }
        }
        { std::lock_guard<std::mutex> lk(g_mtx); g_snap = std::move(s); }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

// ============================================================
//  Features
// ============================================================
static XMMATRIX BuildVP(const Vec3& pos, const Quat& rot, float fovDeg, float aspect)
{
    XMMATRIX world = XMMatrixRotationQuaternion(XMVectorSet(rot.x, rot.y, rot.z, rot.w))
                   * XMMatrixTranslation(pos.x, pos.y, pos.z);
    XMMATRIX proj  = XMMatrixPerspectiveFovLH(XMConvertToRadians(fovDeg), aspect, 0.05f, 2000.f);
    return world * XMMatrixInverse(nullptr, world) * proj;
}

static bool W2S(const XMMATRIX& vp, const Vec3& p, int sw, int sh, Vec2& out)
{
    XMVECTOR v = XMVector3TransformCoord(XMVectorSet(p.x, p.y, p.z, 1.f), vp);
    float z = XMVectorGetZ(v);
    if (z < 0.f || z > 1.f) return false;
    out = { (XMVectorGetX(v) * 0.5f + 0.5f) * sw, (-XMVectorGetY(v) * 0.5f + 0.5f) * sh };
    return true;
}

static void MoveMouse(float dx, float dy)
{
    INPUT in{}; in.type = INPUT_MOUSE;
    in.mi.dx = (LONG)std::lround(dx);
    in.mi.dy = (LONG)std::lround(dy);
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &in, sizeof(in));
}

static Vec3 AimPoint(const Entity& e)
{
    if (e.boneMask & (1u << cfg.aimBone)) return e.bone[cfg.aimBone];
    Vec3 p = e.pos;
    p.y += cfg.aimBone == B_HEAD ? 1.68f : cfg.aimBone == B_CHEST ? 1.15f : 0.9f;
    return p;
}

static void RunAim(const Snapshot& s, const XMMATRIX& vp, int sw, int sh)
{
    static uintptr_t locked = 0;
    if (!cfg.aim || cfg.menu || !s.haveCam || !(GetAsyncKeyState(cfg.aimKey) & 0x8000)) { locked = 0; return; }

    Vec2 center{ sw * 0.5f, sh * 0.5f };

    auto pick = [&](uintptr_t force) -> Entity* {
        Entity* best = nullptr; float bestScore = FLT_MAX;
        for (auto& e : s.ents) {
            if (force && e.ptr != force) continue;
            Vec2 sp;
            if (!W2S(vp, AimPoint(e), sw, sh, sp)) continue;
            float d = std::hypot(sp.x - center.x, sp.y - center.y);
            if (d > cfg.fovRadius) continue;
            float score = d + e.dist * 0.3f;
            if (score < bestScore) { bestScore = score; best = &e; }
        }
        return best;
    };

    Entity* t = pick(locked);
    if (!t) { locked = 0; t = pick(0); }
    if (!t) return;
    locked = t->ptr;

    Vec2 sp;
    if (!W2S(vp, AimPoint(*t), sw, sh, sp)) return;

    float dx = sp.x - center.x, dy = sp.y - center.y;
    if (cfg.aimMode == 0) { float k = 1.f / std::max(1.f, cfg.smooth); dx *= k; dy *= k; }
    if (std::hypot(dx, dy) < 0.4f) return;
    MoveMouse(dx, dy);
}

static void RunFreecam(const Snapshot& s)
{
    static bool active = false;
    static Vec3 savedPos{}; static Quat savedRot{};

    if (!cfg.freecam || !s.haveCam || !s.camTransform) {
        if (active && s.camTransform) {
            mem.Write<Vec3>(s.camTransform + T_POS, savedPos);
            mem.Write<Quat>(s.camTransform + T_ROT, savedRot);
            active = false;
        }
        return;
    }
    if (!active) {
        savedPos = mem.Read<Vec3>(s.camTransform + T_POS);
        savedRot = mem.Read<Quat>(s.camTransform + T_ROT);
        active = true;
    }

    XMMATRIX r = XMMatrixRotationQuaternion(XMVectorSet(savedRot.x, savedRot.y, savedRot.z, savedRot.w));
    XMVECTOR fwd = r.r[2], rgt = r.r[0], up = XMVectorSet(0, 1, 0, 0);
    XMVECTOR mv = XMVectorZero();
    if (GetAsyncKeyState('W') & 0x8000) mv = XMVectorAdd(mv, fwd);
    if (GetAsyncKeyState('S') & 0x8000) mv = XMVectorSubtract(mv, fwd);
    if (GetAsyncKeyState('D') & 0x8000) mv = XMVectorAdd(mv, rgt);
    if (GetAsyncKeyState('A') & 0x8000) mv = XMVectorSubtract(mv, rgt);
    if (GetAsyncKeyState(VK_SPACE) & 0x8000) mv = XMVectorAdd(mv, up);
    if (GetAsyncKeyState(VK_LCONTROL) & 0x8000) mv = XMVectorSubtract(mv, up);

    mv = XMVectorScale(mv, cfg.camSpeed * 0.016f);
    XMFLOAT3 d; XMStoreFloat3(&d, mv);
    savedPos.x += d.x; savedPos.y += d.y; savedPos.z += d.z;
    mem.Write<Vec3>(s.camTransform + T_POS, savedPos);
}

// ============================================================
//  Overlay
// ============================================================
static HWND g_game = nullptr, g_over = nullptr;
static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static IDXGISwapChain* g_swap = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return true;
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

static bool CreateDevice()
{
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.BufferDesc.RefreshRate = { 0, 1 };
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = g_over;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL lvl;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        levels, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &lvl, &g_ctx))) return false;

    ID3D11Texture2D* back = nullptr;
    g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back);
    if (!back) return false;
    g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
    return g_rtv != nullptr;
}

static bool InitOverlay()
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_VREDRAW | CS_HREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"rr_overlay";
    RegisterClassExW(&wc);

    RECT cr{}; GetClientRect(g_game, &cr);
    POINT pt{ cr.left, cr.top }; ClientToScreen(g_game, &pt);

    g_over = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW,
        wc.lpszClassName, L"", WS_POPUP, pt.x, pt.y, cr.right - cr.left, cr.bottom - cr.top,
        nullptr, nullptr, wc.hInstance, nullptr);
    if (!g_over) return false;

    MARGINS m{ -1, -1, -1, -1 };
    DwmExtendFrameIntoClientArea(g_over, &m);
    if (!CreateDevice()) return false;

    ShowWindow(g_over, SW_SHOW);
    SetLayeredWindowAttributes(g_over, 0, 255, LWA_ALPHA);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(g_over);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    return true;
}

static void SetClickThrough(bool on)
{
    LONG_PTR ex = GetWindowLongPtrW(g_over, GWL_EXSTYLE);
    ex = on ? (ex | WS_EX_TRANSPARENT) : (ex & ~WS_EX_TRANSPARENT);
    SetWindowLongPtrW(g_over, GWL_EXSTYLE, ex);
}

static void DrawMenu()
{
    ImGui::SetNextWindowSize({ 380, 470 }, ImGuiCond_FirstUseEver);
    ImGui::Begin("ROB RUN", &cfg.menu);

    if (ImGui::BeginTabBar("t")) {
        if (ImGui::BeginTabItem("Aim")) {
            ImGui::Checkbox("Enable", &cfg.aim);
            ImGui::RadioButton("Lock (soft)", &cfg.aimMode, 0); ImGui::SameLine();
            ImGui::RadioButton("Aimbot (snap)", &cfg.aimMode, 1);
            ImGui::SliderFloat("FOV", &cfg.fovRadius, 10.f, 500.f, "%.0f px");
            ImGui::SliderFloat("Smooth", &cfg.smooth, 1.f, 30.f, "%.1f");
            const char* bn[] = { "Head", "Chest", "Hips" };
            int b = cfg.aimBone == B_HEAD ? 0 : cfg.aimBone == B_CHEST ? 1 : 2;
            if (ImGui::Combo("Bone", &b, bn, 3)) cfg.aimBone = b == 0 ? B_HEAD : b == 1 ? B_CHEST : B_HIPS;
            const char* kn[] = { "RMB", "LMB", "Shift", "Alt" };
            int k = cfg.aimKey == VK_RBUTTON ? 0 : cfg.aimKey == VK_LBUTTON ? 1 : cfg.aimKey == VK_SHIFT ? 2 : 3;
            if (ImGui::Combo("Key", &k, kn, 4))
                cfg.aimKey = k == 0 ? VK_RBUTTON : k == 1 ? VK_LBUTTON : k == 2 ? VK_SHIFT : VK_MENU;
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("ESP")) {
            ImGui::Checkbox("Enable", &cfg.esp);
            ImGui::Checkbox("Box", &cfg.box);
            ImGui::Checkbox("Skeleton", &cfg.skeleton);
            ImGui::Checkbox("Name", &cfg.name);
            ImGui::Checkbox("Health", &cfg.health);
            ImGui::Checkbox("Distance", &cfg.dist);
            ImGui::Checkbox("Snaplines", &cfg.snapline);
            ImGui::SliderFloat("Max dist", &cfg.maxDist, 20.f, 800.f, "%.0f m");
            ImGui::SliderFloat("Skeleton dist", &cfg.skelDist, 10.f, 400.f, "%.0f m");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("World")) {
            ImGui::Checkbox("Freecam", &cfg.freecam);
            ImGui::SliderFloat("Speed", &cfg.camSpeed, 1.f, 60.f, "%.0f");
            ImGui::TextDisabled("WASD fly, SPACE/CTRL up-down");
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::Separator();
    ImGui::TextDisabled("INSERT menu   END unload   F2 rescan");
    ImGui::End();
}

static void RenderFrame()
{
    if (IsIconic(g_game)) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); return; }

    RECT cr{}; GetClientRect(g_game, &cr);
    POINT pt{ cr.left, cr.top }; ClientToScreen(g_game, &pt);
    int w = cr.right - cr.left, h = cr.bottom - cr.top;
    if (w <= 0 || h <= 0) return;
    SetWindowPos(g_over, HWND_TOPMOST, pt.x, pt.y, w, h, SWP_NOACTIVATE);

    Snapshot s;
    { std::lock_guard<std::mutex> lk(g_mtx); s = g_snap; }

    XMMATRIX vp = BuildVP(s.camPos, s.camRot, s.fov, (float)w / (float)h);

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::GetIO().DisplaySize = { (float)w, (float)h };
    ImGui::NewFrame();

    auto* dl = ImGui::GetBackgroundDrawList();

    if (cfg.esp && s.haveCam) {
        for (auto& e : s.ents) {
            Vec2 head, feet;
            if (!W2S(vp, { e.pos.x, e.pos.y + 1.85f, e.pos.z }, w, h, head)) continue;
            if (!W2S(vp, e.pos, w, h, feet)) continue;
            float bh = feet.y - head.y;
            if (bh < 4.f || bh > 1400.f) continue;
            float bw = bh * 0.42f;
            ImU32 col = IM_COL32(255, 90, 90, 235);

            if (cfg.skeleton && e.boneMask)
                for (auto& pr : SKEL) {
                    if (!(e.boneMask & (1u << pr[0])) || !(e.boneMask & (1u << pr[1]))) continue;
                    Vec2 a, b;
                    if (!W2S(vp, e.bone[pr[0]], w, h, a) || !W2S(vp, e.bone[pr[1]], w, h, b)) continue;
                    dl->AddLine({ a.x, a.y }, { b.x, b.y }, IM_COL32(255, 255, 255, 215), 1.3f);
                }
            if (cfg.box) dl->AddRect({ head.x - bw / 2, head.y }, { head.x + bw / 2, feet.y }, col, 0.f, 0, 1.6f);
            if (cfg.health) {
                float hp = std::clamp(e.hp / e.maxhp, 0.f, 1.f);
                dl->AddRectFilled({ head.x - bw / 2 - 5, head.y }, { head.x - bw / 2 - 2, feet.y }, IM_COL32(0, 0, 0, 165));
                dl->AddRectFilled({ head.x - bw / 2 - 5, feet.y - bh * hp }, { head.x - bw / 2 - 2, feet.y }, IM_COL32(90, 255, 120, 225));
            }
            if (cfg.name && !e.name.empty()) {
                ImVec2 ts = ImGui::CalcTextSize(e.name.c_str());
                dl->AddText({ head.x - ts.x / 2, head.y - ts.y - 2 }, IM_COL32(255, 255, 255, 245), e.name.c_str());
            }
            if (cfg.dist) {
                char b[24]; snprintf(b, sizeof(b), "%.0fm", e.dist);
                ImVec2 ts = ImGui::CalcTextSize(b);
                dl->AddText({ head.x - ts.x / 2, feet.y + 2 }, IM_COL32(200, 200, 200, 235), b);
            }
            if (cfg.snapline) dl->AddLine({ w / 2.f, (float)h }, { head.x, head.y }, IM_COL32(255, 255, 255, 130), 1.f);
        }
    }

    if (cfg.aim) dl->AddCircle({ w / 2.f, h / 2.f }, cfg.fovRadius, IM_COL32(255, 255, 255, 100), 64, 1.f);

    if (cfg.menu) DrawMenu();

    RunAim(s, vp, w, h);
    RunFreecam(s);

    ImGui::Render();
    const float clear[4] = { 0, 0, 0, 0 };
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    g_ctx->ClearRenderTargetView(g_rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_swap->Present(1, 0);
}

// ============================================================
//  Config
// ============================================================
static std::string CfgPath()
{
    char buf[MAX_PATH]{}; GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string p = buf; return p.substr(0, p.rfind('\\')) + "\\RobRun.cfg";
}

static void LoadConfig()
{
    std::string p = CfgPath();
    FILE* f = fopen(p.c_str(), "r");
    if (!f) {
        if ((f = fopen(p.c_str(), "w"))) {
            fprintf(f, "[classes]\nplayer=%s\ncamera=%s\nrenderer=%s\n\n[fields]\nhealth=%s\nmaxHealth=%s\nname=%s\ntransform=%s\nbones=%s\n",
                cn.player.c_str(), cn.camera.c_str(), cn.renderer.c_str(),
                cn.health.c_str(), cn.maxHealth.c_str(), cn.name.c_str(), cn.transform.c_str(), cn.bones.c_str());
            fclose(f);
        }
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        std::string l = line;
        auto eq = l.find('=');
        if (eq == std::string::npos) continue;
        std::string k = l.substr(0, eq), v = l.substr(eq + 1);
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r')) v.pop_back();
        if (k == "player") cn.player = v;
        else if (k == "camera") cn.camera = v;
        else if (k == "renderer") cn.renderer = v;
        else if (k == "health") cn.health = v;
        else if (k == "maxHealth") cn.maxHealth = v;
        else if (k == "name") cn.name = v;
        else if (k == "transform") cn.transform = v;
        else if (k == "bones") cn.bones = v;
    }
    fclose(f);
}

// ============================================================
//  Entry
// ============================================================
int main()
{
    LoadConfig();

    printf("[*] waiting for ROB RUN...\n");
    while (!g_game) {
        g_game = FindWindowW(L"UnityWndClass", nullptr);
        if (g_game) {
            DWORD pid = 0; GetWindowThreadProcessId(g_game, &pid);
            if (pid && mem.Attach(L"RobRun.exe")) break;
            g_game = nullptr;
        }
        Sleep(300);
    }

    if (!mem.BuildRegions()) { printf("[!] region map failed\n"); getchar(); return 1; }
    printf("[*] resolving %s / %s ...\n", cn.player.c_str(), cn.camera.c_str());
    if (!ResolveAll()) {
        printf("[!] %s\n    fix RobRun.cfg, then re-run\n", g.err.c_str());
        getchar(); return 1;
    }
    printf("[+] ok  player=%llX cam=%llX hp=0x%llX bones=0x%llX\n",
        (unsigned long long)g.kPlayer, (unsigned long long)g.kCamera,
        (unsigned long long)g.oHealth, (unsigned long long)g.oBones);

    if (!InitOverlay()) { printf("[!] overlay failed\n"); getchar(); return 1; }
    std::thread(GameThread).detach();

    bool menuDown = false;
    while (g_run) {
        bool down = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0;
        if (down && !menuDown) {
            cfg.menu = !cfg.menu;
            SetClickThrough(!cfg.menu);
            SetForegroundWindow(g_over);
        }
        menuDown = down;

        if (GetAsyncKeyState(VK_END) & 0x8000) break;
        if (GetAsyncKeyState(VK_F2) & 0x8000) {
            mem.BuildRegions();
            if (!ResolveAll()) printf("[!] %s\n", g.err.c_str());
            else printf("[+] rescanned\n");
        }

        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        RenderFrame();
    }

    g_run = false; Sleep(50);
    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    if (g_rtv) g_rtv->Release();
    if (g_swap) g_swap->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
    DestroyWindow(g_over);
    return 0;
}
