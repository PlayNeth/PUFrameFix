#include "common.h"
#include "interp.h"
#include "config.h"
#include "log.h"
#include "helpers.h"
#include "timing.h"
#include "perf.h"

// ---------------------------------------------------------------------------
// Interpolation
// ---------------------------------------------------------------------------
// The race loop (0x4152E0) runs the simulation in steps (0x414FF0, called at
// 0x415C43 and 0x415C48) of 1/64 s: the timer thread's 128 Hz callback
// (0x4A45D0) counts [0x6559EC] up at 64 Hz and the loop catches up with it.
// [0x606AC4] counts the steps. Each step runs the task lists, the cameras
// (0x463C30) included. Then the frame is drawn (0x4689C0 at 0x415C7A), unless
// no step was due and the 64 Hz count hasn't moved ([0x606AAC] set to 1 at
// 0x415BB0), so frames are at most 64 a second.
//
// Drawing reads the car's place and orientation (car +0x330, a 3x3 matrix at
// +0x364; 0x4432B0) and the camera's ([0x627E68 + 0x10C * player] +0x3C and
// +0x94; 0x464F80), so those are what's blended, the same way as HSFrameFix:
//  - after each step the cars and the cameras are copied into a ring;
//  - the frame's time on a smoothed copy of the steps' timeline, interpDelay
//    steps behind, picks the two steps around it, and the cars and the
//    cameras are set between them for that frame only;
//  - what can't be blended (a camera cut: other camera type or car, or a
//    jump past maxStepDistance / maxStepAngle, looking back among them; a
//    car's jump) is drawn as it was in the step nearer to the frame's time,
//    so the frame never shows the newest step and then goes back.
// 0x415BB0 is skipped, so a frame is drawn on every pass of the loop, paced
// by the display (or targetFPS).
//
// Differences from HS:
//  - With preciseTicks the step period is two of the timer's ticks. Without
//    it, it's measured from the steps' arrival times: the game's timer asks
//    for 128 Hz but runs on whole milliseconds.
//  - The in-car camera turns its own matrix while it's drawn (0x465030, and
//    0x464BF0 with flag 8), so the cameras are always put back after a frame,
//    blended or not, else a second frame without a step would turn it again.
//  - The camera-only updates (0x463C30 at 0x41582B, 0x415C37 for slow replays
//    and 0x415C69 while paused) clear the ring: there's no step to blend from.
// Cars come from the game's lists (0x40F160 puts each car in them).
static const DWORD kCallStep1 = 0x415C43, kCallStep2 = 0x415C48;
static const DWORD kCallRender = 0x415C7A;
static const DWORD kCamOnly[] = { 0x41582B, 0x415C37, 0x415C69 };
static const DWORD kNoNewFrame = 0x415BB0;
static const BYTE kCallStep1Bytes[] = { 0xE8, 0xA8, 0xF3, 0xFF, 0xFF };
static const BYTE kCallStep2Bytes[] = { 0xE8, 0xA3, 0xF3, 0xFF, 0xFF };
static const BYTE kCallRenderBytes[] = { 0xE8, 0x41, 0x2D, 0x05, 0x00 };
static const BYTE kCamOnlyBytes[3][5] = {
    { 0xE8, 0x00, 0xE4, 0x04, 0x00 }, { 0xE8, 0xF4, 0xDF, 0x04, 0x00 }, { 0xE8, 0xC2, 0xDF, 0x04, 0x00 } };
static const BYTE kNoNewFrameBytes[] = { 0x89, 0x3D, 0xAC, 0x6A, 0x60, 0x00 };   // mov [0x606AAC], edi
static const DWORD kStepCount = 0x606AC4;
static const DWORD kCamState = 0x627E68, kCamStride = 0x10C;
static const struct { DWORD list, count; } kCarLists[] = {
    { 0x5E8B34, 0x5E8B58 }, { 0x5E8C00, 0x5E8BFC }, { 0x5E8C24, 0x5E8B5C }, { 0x5E8E2C, 0x5E8AE8 },
    { 0x5E8B10, 0x5E8AB8 }, { 0x5E8AEC, 0x5E8E28 }, { 0x5E8BD4, 0x5E8BF8 }, { 0x5E8B60, 0x5E8E24 } };
static const int kListMax = 9;                  // each list's room before the next variable

extern "C" { DWORD g_fnSimStep = 0x414FF0, g_fnRender = 0x4689C0, g_fnCamUpdate = 0x463C30; }

struct Xform { float p[3]; float m[9]; };
struct Entry { DWORD obj; int kind; Xform x; };   // kind: 0 car, 1 camera
static const int kMaxEntries = 64;
struct Snapshot {
    int n = 0; long step = 0;
    DWORD camCar[2] = {}; short camType[2] = {};
    DWORD camTgt[2] = {}; Xform tgt[2];                  // the camera's target (+0x1C) and its place, for BlendCam
    Entry e[kMaxEntries];
};
static const int kRing = 4;
static Snapshot g_ring[kRing];                  // g_ring[g_head] is the newest
static int g_head = 0, g_ringN = 0;
static long g_lastStep = 0;
static LONGLONG g_clockT0 = 0;                  // step s is shown at g_clockT0 + s * g_stepQpc
static double g_stepQpc = 0;
static bool g_clockValid = false;
static LONGLONG g_rateT = 0; static long g_rateStep = 0;   // where the period's measurement started

static inline DWORD PosOff(int kind) { return kind ? 0x3C : 0x330; }
static inline DWORD MatOff(int kind) { return kind ? 0x94 : 0x364; }
static inline void ReadXform(DWORD obj, int kind, Xform* x) {
    memcpy(x->p, (void*)(obj + PosOff(kind)), 12);
    memcpy(x->m, (void*)(obj + MatOff(kind)), 36);
}
static inline void WriteXform(DWORD obj, int kind, const Xform& x) {
    memcpy((void*)(obj + PosOff(kind)), x.p, 12);
    memcpy((void*)(obj + MatOff(kind)), x.m, 36);
}

static void Collect(Snapshot& s) {
    s.n = 0;
    DWORD seen[sizeof kCarLists / sizeof kCarLists[0] * kListMax]; int ns = 0;
    for (const auto& l : kCarLists) {
        long n = *(long*)l.count;
        if (n < 0) n = 0;
        if (n > kListMax) n = kListMax;
        for (long i = 0; i < n && s.n < kMaxEntries - 2; i++) {
            DWORD car = ((DWORD*)l.list)[i];
            if (!car) continue;
            bool dup = false;
            for (int k = 0; k < ns; k++) if (seen[k] == car) { dup = true; break; }
            if (dup) continue;
            seen[ns++] = car;
            if (IsBadReadPtr((void*)(car + 0x330), 0x58)) continue;
            Entry& e = s.e[s.n++]; e.obj = car; e.kind = 0;
            ReadXform(car, 0, &e.x);
        }
    }
    for (int v = 0; v < 2; v++) {
        DWORD cam = kCamState + v * kCamStride;
        s.camCar[v] = *(DWORD*)(cam + 0x18);
        s.camType[v] = *(short*)(cam + 0xD4);
        DWORD tg = *(DWORD*)(cam + 0x1C);
        s.camTgt[v] = tg && !IsBadReadPtr((void*)(tg + 0x330), 0x58) ? tg : 0;
        if (s.camTgt[v]) ReadXform(tg, 0, &s.tgt[v]);
        Entry& e = s.e[s.n++]; e.obj = cam; e.kind = 1;
        ReadXform(cam, 1, &e.x);
    }
}

static unsigned long g_steps = 0, g_resets = 0, g_renders = 0, g_blended = 0, g_cuts = 0, g_clamped = 0;

extern "C" void __cdecl OnSimStep() {
    LONGLONG now = Qpc();
    long idx = *(long*)kStepCount;
    if (g_ringN && (idx <= g_lastStep || idx - g_lastStep > 16)) {
        g_ringN = 0; g_clockValid = false; g_resets++;          // a restart or a jump: no blending across it
    }
    g_lastStep = idx;
    g_head = (g_head + 1) % kRing;
    Collect(g_ring[g_head]);
    g_ring[g_head].step = idx;
    if (g_ringN < kRing) g_ringN++;
    g_steps++;

    // The period: with precise ticks it's exactly two of the game's ticks;
    // otherwise it's measured over at least 128 steps, then followed.
    if (g_preciseTicksOn) g_stepQpc = 2.0 * (double)TickPeriodQpc();
    else if (!g_rateT || idx < g_rateStep) { g_rateT = now; g_rateStep = idx; }
    else if (idx - g_rateStep >= 128) {
        double p = (double)(now - g_rateT) / (double)(idx - g_rateStep);
        double nominal = (double)g_qpf.QuadPart / 64.0;
        if (p > nominal * 0.8 && p < nominal * 1.25) g_stepQpc += (p - g_stepQpc) / 2;
        g_rateT = now; g_rateStep = idx;
    }
    LONGLONG t0 = now - (LONGLONG)((double)idx * g_stepQpc);
    if (!g_clockValid) { g_clockT0 = t0; g_clockValid = true; }
    else {
        LONGLONG d = t0 - g_clockT0, lim = (LONGLONG)(4 * g_stepQpc);
        if (d > lim || d < -lim) g_clockT0 = t0;                  // lost: start over from here
        else g_clockT0 += d / 32;                                 // slow follow
    }
}
extern "C" void __cdecl OnCamOnly() { g_ringN = 0; g_clockValid = false; }

// Interpolation math, from HSFrameFix.
struct Quat { float w, x, y, z; };
static Quat MatToQuat(const float* m) {
    Quat q; float tr = m[0] + m[4] + m[8];
    if (tr > 0) { float s = sqrtf(tr + 1.0f) * 2; q.w = 0.25f * s; q.x = (m[7] - m[5]) / s;
                  q.y = (m[2] - m[6]) / s; q.z = (m[3] - m[1]) / s; }
    else if (m[0] > m[4] && m[0] > m[8]) { float s = sqrtf(1.0f + m[0] - m[4] - m[8]) * 2;
                  q.w = (m[7] - m[5]) / s; q.x = 0.25f * s; q.y = (m[1] + m[3]) / s; q.z = (m[2] + m[6]) / s; }
    else if (m[4] > m[8]) { float s = sqrtf(1.0f + m[4] - m[0] - m[8]) * 2;
                  q.w = (m[2] - m[6]) / s; q.x = (m[1] + m[3]) / s; q.y = 0.25f * s; q.z = (m[5] + m[7]) / s; }
    else { float s = sqrtf(1.0f + m[8] - m[0] - m[4]) * 2;
                  q.w = (m[3] - m[1]) / s; q.x = (m[2] + m[6]) / s; q.y = (m[5] + m[7]) / s; q.z = 0.25f * s; }
    return q;
}
static void QuatToMat(const Quat& q, float* m) {
    float xx = q.x*q.x, yy = q.y*q.y, zz = q.z*q.z, xy = q.x*q.y, xz = q.x*q.z, yz = q.y*q.z,
          wx = q.w*q.x, wy = q.w*q.y, wz = q.w*q.z;
    m[0] = 1 - 2*(yy+zz); m[1] = 2*(xy-wz);     m[2] = 2*(xz+wy);
    m[3] = 2*(xy+wz);     m[4] = 1 - 2*(xx+zz); m[5] = 2*(yz-wx);
    m[6] = 2*(xz-wy);     m[7] = 2*(yz+wx);     m[8] = 1 - 2*(xx+yy);
}
static bool IsRotation(const float* m) {
    for (int r = 0; r < 3; r++) {
        float l = m[r*3]*m[r*3] + m[r*3+1]*m[r*3+1] + m[r*3+2]*m[r*3+2];
        if (fabsf(l - 1.0f) > 0.02f) return false;
    }
    float det = m[0]*(m[4]*m[8]-m[5]*m[7]) - m[1]*(m[3]*m[8]-m[5]*m[6]) + m[2]*(m[3]*m[7]-m[4]*m[6]);
    return fabsf(det - 1.0f) < 0.05f;
}
// False when the pair shouldn't be blended (a jump).
static bool Blend(const Xform& a, const Xform& b, float t, Xform* out) {
    float dx = b.p[0]-a.p[0], dy = b.p[1]-a.p[1], dz = b.p[2]-a.p[2];
    if (dx*dx + dy*dy + dz*dz > g_cfg.maxStepDistance * g_cfg.maxStepDistance) return false;
    for (int i = 0; i < 3; i++) out->p[i] = a.p[i] + (b.p[i] - a.p[i]) * t;
    if (!memcmp(a.m, b.m, 36)) { memcpy(out->m, b.m, 36); return true; }
    if (!IsRotation(a.m) || !IsRotation(b.m)) {               // not a pure rotation: a plain lerp
        for (int i = 0; i < 9; i++) out->m[i] = a.m[i] + (b.m[i] - a.m[i]) * t;
        return true;
    }
    Quat qa = MatToQuat(a.m), qb = MatToQuat(b.m);
    float d = qa.w*qb.w + qa.x*qb.x + qa.y*qb.y + qa.z*qb.z;
    if (d < 0) { qb.w = -qb.w; qb.x = -qb.x; qb.y = -qb.y; qb.z = -qb.z; d = -d; }
    if (d > 1) d = 1;
    if (2.0f * acosf(d) * 57.29578f > g_cfg.maxStepAngle) return false;
    Quat q;
    if (d > 0.9995f) {
        q.w = qa.w + (qb.w-qa.w)*t; q.x = qa.x + (qb.x-qa.x)*t;
        q.y = qa.y + (qb.y-qa.y)*t; q.z = qa.z + (qb.z-qa.z)*t;
    } else {
        float th = acosf(d), s = sinf(th), wa = sinf((1-t)*th)/s, wb = sinf(t*th)/s;
        q.w = qa.w*wa + qb.w*wb; q.x = qa.x*wa + qb.x*wb; q.y = qa.y*wa + qb.y*wb; q.z = qa.z*wa + qb.z*wb;
    }
    float l = sqrtf(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
    if (l < 1e-6f) return false;
    q.w /= l; q.x /= l; q.y /= l; q.z /= l;
    QuatToMat(q, out->m);
    return true;
}

// A camera that looks at a target (a chase camera: flag 8 of +0xD8, its
// matrix made again while drawn, 0x464BF0) is judged by where it is around
// the target, not by its matrix: looking back moves it to the other side of
// the car one step before its own matrix turns, and that move, the car's
// length less the car's travel in a step, can be under maxStepDistance, so
// it was blended straight through the car (the stutter when letting go of
// look back). Such a camera is a cut when its place around the target turns
// more than maxStepAngle or moves more than maxStepDistance in the pair; its
// own matrix, unused, is blended when it can be and else is the nearer one.
static bool BlendCam(const Xform& a, const Xform& b, const Xform* ta, const Xform* tb, bool lookAt, float t, Xform* out) {
    if (!ta || !tb) return Blend(a, b, t, out);
    float oa[3], ob[3], la = 0, lb = 0, dot = 0, jump = 0;
    for (int i = 0; i < 3; i++) {
        oa[i] = a.p[i] - ta->p[i]; ob[i] = b.p[i] - tb->p[i];
        la += oa[i] * oa[i]; lb += ob[i] * ob[i]; dot += oa[i] * ob[i];
        jump += (ob[i] - oa[i]) * (ob[i] - oa[i]);
    }
    if (jump > g_cfg.maxStepDistance * g_cfg.maxStepDistance) return false;
    if (la > 0.25f && lb > 0.25f) {
        float c = dot / sqrtf(la * lb);
        c = c > 1 ? 1 : c < -1 ? -1 : c;
        if (acosf(c) * 57.29578f > g_cfg.maxStepAngle) return false;
    }
    if (Blend(a, b, t, out)) return true;
    if (!lookAt) return false;
    for (int i = 0; i < 3; i++) out->p[i] = a.p[i] + (b.p[i] - a.p[i]) * t;
    memcpy(out->m, (t < 0.5f ? a : b).m, 36);
    return true;
}

// The frame's time follows a smoothed frame clock: frames reach the screen
// on the display's schedule, not when the CPU happens to start them.
static LONGLONG g_ftLast = 0, g_ftInterval = 0;
static LONGLONG FrameTime() {
    LONGLONG now = Qpc();
    if (!g_ftLast) { g_ftLast = now; return now; }
    LONGLONG d = now - g_ftLast;
    if (!g_ftInterval) g_ftInterval = d;
    LONGLONG err = now - (g_ftLast + g_ftInterval), ft;
    if (g_ftInterval > 0 && err < g_ftInterval / 2 && err > -g_ftInterval / 2) {
        ft = g_ftLast + g_ftInterval + err / 8;                    // on schedule: follow gently
        g_ftInterval += (d - g_ftInterval) / 16;
    } else {
        ft = now;                                                  // a hitch or a rate change: resync
        if (d > 0 && d < g_qpf.QuadPart / 10) g_ftInterval = d;
    }
    g_ftLast = ft;
    return ft;
}

static HANDLE g_limTimer = nullptr;
static LONGLONG g_limNext = 0;
static void Limiter() {
    if (g_cfg.targetFPS <= 0) return;
    LONGLONG period = g_qpf.QuadPart / g_cfg.targetFPS, now = Qpc();
    if (g_limNext && now < g_limNext) { WaitUntil(g_limTimer, g_limNext); now = Qpc(); }
    if (!g_limNext || now - g_limNext > period) g_limNext = now + period; else g_limNext += period;
}

static const Entry* FindEntry(const Snapshot& s, DWORD obj, int kind) {
    for (int j = 0; j < s.n; j++) if (s.e[j].obj == obj && s.e[j].kind == kind) return &s.e[j];
    return nullptr;
}
static Snapshot g_live;                         // the simulation's values while a frame is drawn
static bool g_wrote[kMaxEntries];
static Xform g_camLive[2];
static bool g_camSet[2];                        // the camera's type and car were set for this frame
static short g_camType[2], g_camTypeDraw[2];    // (live, drawn with)
static DWORD g_camCar[2], g_camCarDraw[2];

static void StatsLog() {
    static LONGLONG last = 0;
    static unsigned long lr = 0, ls = 0;
    LONGLONG now = Qpc();
    if (!last) { last = now; lr = g_renders; ls = g_steps; return; }
    if (now - last < (LONGLONG)g_cfg.logEverySeconds * g_qpf.QuadPart) return;
    double sec = (double)(now - last) / (double)g_qpf.QuadPart;
    LogfAsync("interp: %.1f fps, %.2f steps/s (period %.3f ms), blended %lu, cuts %lu, held %lu, resets %lu; "
         "precise ticks %ld, resyncs %ld\n",
         (g_renders - lr) / sec, (g_steps - ls) / sec, g_stepQpc * 1000.0 / (double)g_qpf.QuadPart,
         g_blended, g_cuts, g_clamped, g_resets, (long)g_tickFires, (long)g_tickResyncs);
    last = now; lr = g_renders; ls = g_steps;
    g_blended = g_cuts = g_clamped = 0;
}

static bool g_applied = false;
extern "C" void __cdecl PreRender() {
    Limiter();
    g_renders++;
    if (g_log && g_cfg.logEverySeconds > 0) StatsLog();
    g_applied = false;
    for (int v = 0; v < 2; v++) ReadXform(kCamState + v * kCamStride, 1, &g_camLive[v]);
    // The newest copy must be of the step the game is at (not of a race left earlier).
    if (g_ringN < 2 || !g_clockValid || g_ring[g_head].step != *(long*)kStepCount) return;

    // The frame's place on the steps' timeline, interpDelay steps behind.
    double r = (double)(FrameTime() - g_clockT0) / g_stepQpc - g_cfg.interpDelay;
    const Snapshot* A = nullptr; const Snapshot* B = nullptr;
    for (int k = 0; k + 1 < g_ringN; k++) {
        const Snapshot& nb = g_ring[(g_head - k + kRing) % kRing];
        const Snapshot& na = g_ring[(g_head - k - 1 + kRing) % kRing];
        if (k == 0 && r >= (double)nb.step) { g_clamped++; return; }   // past the newest: as it is
        if (r >= (double)na.step) { A = &na; B = &nb; break; }
    }
    if (!A) {                                    // older than the ring: its oldest pair
        int k = g_ringN - 2;
        B = &g_ring[(g_head - k + kRing) % kRing];
        A = &g_ring[(g_head - k - 1 + kRing) % kRing];
        g_clamped++;
        r = (double)A->step;
    }
    long span = B->step - A->step;
    if (span <= 0 || span > 8) return;
    float t = (float)((r - (double)A->step) / (double)span);
    if (t < 0) t = 0;
    if (t > 1) t = 1;

    // Everything is drawn at the moment r. What can't be blended across
    // this pair takes the snapshot nearer to r, not its live value: the live
    // values are the newest step, one to two steps ahead of r, and drawing
    // them for the frames of a cut (looking back, a camera switch, a jump)
    // and then going back to r made the picture jump ahead and back.
    //  - A camera that changed type or car between A and B, or whose move
    //    between them is too large to blend: the nearer snapshot's camera.
    //  - A camera that changed type or car after B (the game already uses
    //    another one): B's camera, until r reaches the change.
    //  - A car that can't be blended: the nearer snapshot's place.
    // The cameras' type and car are set for the frame and put back after it.
    const Snapshot* N = t < 0.5f ? A : B;
    Collect(g_live);
    for (int v = 0; v < 2; v++) {
        DWORD cam = kCamState + v * kCamStride;
        g_camSet[v] = false;
        const Entry* ca = FindEntry(*A, cam, 1);
        const Entry* cb = FindEntry(*B, cam, 1);
        if (!ca || !cb) continue;
        const Snapshot* use = nullptr;
        Xform x;
        if (g_live.camType[v] != B->camType[v] || g_live.camCar[v] != B->camCar[v]) use = B;
        else if (A->camType[v] != B->camType[v] || A->camCar[v] != B->camCar[v]) use = N;
        else {
            bool tgt = A->camTgt[v] && A->camTgt[v] == B->camTgt[v];
            bool lookAt = (*(BYTE*)(cam + 0xD8) & 8) != 0;
            if (!BlendCam(ca->x, cb->x, tgt ? &A->tgt[v] : nullptr, tgt ? &B->tgt[v] : nullptr, lookAt, t, &x)) use = N;
        }
        if (use) {
            g_cuts++;
            WriteXform(cam, 1, (use == A ? ca : cb)->x);
            g_camType[v] = *(short*)(cam + 0xD4); g_camCar[v] = *(DWORD*)(cam + 0x18);
            g_camTypeDraw[v] = use->camType[v]; g_camCarDraw[v] = use->camCar[v];
            *(short*)(cam + 0xD4) = use->camType[v]; *(DWORD*)(cam + 0x18) = use->camCar[v];
            g_camSet[v] = true;
        } else WriteXform(cam, 1, x);
    }
    for (int i = 0; i < g_live.n; i++) {
        g_wrote[i] = false;
        const Entry& cur = g_live.e[i];
        if (cur.kind != 0) continue;
        const Entry* pa = FindEntry(*A, cur.obj, 0);
        const Entry* pb = FindEntry(*B, cur.obj, 0);
        if (!pa || !pb) continue;
        Xform x;
        if (Blend(pa->x, pb->x, t, &x)) WriteXform(cur.obj, 0, x);
        else WriteXform(cur.obj, 0, (N == A ? pa : pb)->x);
        g_wrote[i] = true;
    }
    g_blended++;
    g_applied = true;
}
extern "C" void __cdecl PostRender() {
    if (g_applied)
        for (int i = 0; i < g_live.n; i++)
            if (g_wrote[i] && g_live.e[i].kind == 0) WriteXform(g_live.e[i].obj, 0, g_live.e[i].x);
    for (int v = 0; v < 2; v++) {
        DWORD cam = kCamState + v * kCamStride;
        WriteXform(cam, 1, g_camLive[v]);
        if (!g_camSet[v]) continue;              // the live type and car back, unless the render changed them
        if (*(short*)(cam + 0xD4) == g_camTypeDraw[v]) *(short*)(cam + 0xD4) = g_camType[v];
        if (*(DWORD*)(cam + 0x18) == g_camCarDraw[v]) *(DWORD*)(cam + 0x18) = g_camCar[v];
        g_camSet[v] = false;
    }
    g_applied = false;
}

extern "C" void StepStub();
extern "C" void RenderStub();
extern "C" void CamOnlyStub();
asm(".text\n"
    ".globl _StepStub\n"
    "_StepStub:\n"
    "    pushfl\n"
    "    pushal\n"
    "    call _ProfSimBegin\n"
    "    popal\n"
    "    popfl\n"
    "    call *_g_fnSimStep\n"
    "    pushfl\n"
    "    pushal\n"
    "    call _ProfSimEnd\n"
    "    call _OnSimStep\n"
    "    popal\n"
    "    popfl\n"
    "    ret\n"
    ".globl _RenderStub\n"
    "_RenderStub:\n"                             // ecx = the race's frame object, kept for 0x4689C0
    "    pushfl\n"
    "    pushal\n"
    "    call _PreRender\n"
    "    call _ProfRenderBegin\n"
    "    popal\n"
    "    popfl\n"
    "    call *_g_fnRender\n"
    "    pushfl\n"
    "    pushal\n"
    "    call _ProfRenderEnd\n"
    "    call _PostRender\n"
    "    popal\n"
    "    popfl\n"
    "    ret\n"
    ".globl _CamOnlyStub\n"
    "_CamOnlyStub:\n"
    "    call *_g_fnCamUpdate\n"
    "    pushfl\n"
    "    pushal\n"
    "    call _OnCamOnly\n"
    "    popal\n"
    "    popfl\n"
    "    ret\n");

void InstallInterpolation() {
    if (g_cfg.interpDelay < 0) g_cfg.interpDelay = 0;
    if (g_cfg.interpDelay > 3) g_cfg.interpDelay = 3;
    if (!g_cfg.interpolate) { Logf("interpolation: off (the game's 64 fps)\n"); return; }
    bool ok = Matches(kCallStep1, kCallStep1Bytes, 5) && Matches(kCallStep2, kCallStep2Bytes, 5) &&
              Matches(kCallRender, kCallRenderBytes, 5) && Matches(kNoNewFrame, kNoNewFrameBytes, 6);
    for (int i = 0; i < 3; i++) ok = ok && Matches(kCamOnly[i], kCamOnlyBytes[i], 5);
    if (!ok) { Logf("interpolation: NOT installed (the race loop isn't as expected)\n"); return; }
    g_stepQpc = 2.0 * (double)TickPeriodQpc();    // (1/64 s until the game sets its period)
    g_limTimer = CreateHiResTimer();
    WriteCall(kCallStep1, (void*)&StepStub);
    WriteCall(kCallStep2, (void*)&StepStub);
    WriteCall(kCallRender, (void*)&RenderStub);
    for (DWORD a : kCamOnly) WriteCall(a, (void*)&CamOnlyStub);
    static const BYTE nops[6] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
    WriteMem(kNoNewFrame, nops, sizeof nops);
    Logf("interpolation: on (delay %.2f steps, frame limit %d)\n", g_cfg.interpDelay, g_cfg.targetFPS);
}