// xcom2-gog-loadfix: dinput8.dll proxy for XCOM 2 base game (GOG, XCom2.exe built 2016-11-10).
// The engine gives background package loading only 3-20 ms per frame. This hooks
// UObject::ProcessAsyncLoading (in memory only) and lets it run longer while a long load is in progress.
// No file of the game is modified. Uninstall = delete dinput8.dll.
// v1.1.1: no black screen when the map is ready before the loading movie ends (Avenger defence missions);
//         the picture returns after SceneTimeoutSec (60 by default).
// v1.1: the picture of the troop ship can switch off while a mission loads (SceneAuto) and back on by itself;
//       the harmless "Already In Octree" log warnings can be skipped (SkipOctreeWarnings).
// v1.0: logs which folders are checked; recorder off by default.
// v0.4: the game saves its shader cache under Documents but only finds it at startup in the
//       install folder, so it is copied there before the engine starts (ShaderCacheFix).
//       This adds LocalShaderCache-*.upk files to XComGame\CookedPCConsole; no existing game file changes.
// v0.3: removes the repeated whole-list copying in the RequestResources loop (FixResources).
// v0.2: caps idle waiting per frame (IdleMs) and adds a once-per-second recorder (Diag).
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>

#define RVA_PAL     0x000e70d0u  // UObject::ProcessAsyncLoading(bUseTimeLimit, TimeLimit, ExcludeRoot)
#define RVA_FLUSH   0x000ddf01u  // call site in FlushAsyncLoading
#define RVA_WRAP    0x00171a30u  // per-frame caller with the 5 ms budget
#define RVA_PENDING 0x01f02e60u  // number of queued async packages
#define EXE_STAMP   1478815702u
#define RVA_FRAMERET 0x00171a4eu // return address of the once-per-frame call

typedef unsigned long long (*Pal_t)(int, float, void *);
static Pal_t gOrig;
static volatile int *gPending;
static FILE *gLog;
static int gEnabled = 1;
static double gBudget = 50.0, gArm = 250.0, gIdle = 15.0, gFreq;
static int gDiag = 0;
static BYTE *gFrameRet;
// counters read by the recorder thread (diagnostics only, so unsynchronised reads are acceptable)
static volatile LONG gFrames;
static volatile LONG64 gWorkUs, gWaitUs;

static void logf_(const char *fmt, ...) {
  if (!gLog) return;
  SYSTEMTIME t; GetLocalTime(&t);
  fprintf(gLog, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  va_list a; va_start(a, fmt); vfprintf(gLog, fmt, a); va_end(a); fputc('\n', gLog); fflush(gLog);
}
static double now_ms(void) { LARGE_INTEGER c; QueryPerformanceCounter(&c); return c.QuadPart * 1000.0 / gFreq; }

// one "burst" = the queue going from non-empty to empty
static double bStart, bLast, bInside;
static unsigned bFrames;
static double bWait;

static int gSceneKey;                // 0 = the 3D drawing experiment is disabled
static int gSceneAuto;               // 1 = switch by itself, from the game's log
static void scene_frame(void);
static unsigned long long hPal(int useLimit, float limit, void *exclude) {
  static int depth;
  unsigned long long r = 0;
  if ((BYTE *)__builtin_return_address(0) == gFrameRet) InterlockedIncrement(&gFrames);
  if ((gSceneKey || gSceneAuto) && (BYTE *)__builtin_return_address(0) == gFrameRet) scene_frame();
  // blocking flushes, excluded-package calls and nested calls keep the original behaviour
  if (!useLimit || exclude || depth || *gPending <= 0) {
    r = gOrig(useLimit, limit, exclude);
    if (bStart && *gPending <= 0) goto finished;
    return r;
  }
  depth++;
  double t0 = now_ms();
  if (!bStart || t0 - bLast > 5000.0) { bStart = t0; bInside = 0; bWait = 0; bFrames = 0; }
  // short background loads during play are left alone: boost only once the queue has stayed busy
  double budget = (gEnabled && t0 - bStart >= gArm) ? gBudget : 0.0;
  double before = t0;
  r = gOrig(useLimit, limit, exclude);
  double t = now_ms();
  double idle = 0, waited = 0;           // idle = waiting since the loader last did real work
  while (*gPending > 0 && t - t0 < budget) {
    if (t - before < 0.2) {              // nothing to do (disk read in flight, or needs a new frame)
      if (idle >= gIdle) break;          // give the frame back
      double s0 = now_ms(); Sleep(1); double d = now_ms() - s0;
      idle += d; waited += d;
    } else idle = 0;
    before = now_ms();
    double left = budget - (before - t0);
    if (left <= 0) break;
    r = gOrig(1, (float)(left / 1000.0), exclude);
    t = now_ms();
  }
  InterlockedExchangeAdd64(&gWaitUs, (LONG64)(waited * 1000));
  InterlockedExchangeAdd64(&gWorkUs, (LONG64)((t - t0 - waited) * 1000));
  bWait += waited;
  depth--;
  bFrames++; bInside += t - t0; bLast = t;
  if (*gPending > 0) return r;
finished:;
  double total = now_ms() - bStart;
  if (total >= 1000.0)
    logf_("load finished: %.1f s, %u frames, %.1f s working, %.1f s waiting (boost %s)",
          total / 1000.0, bFrames, (bInside - bWait) / 1000.0, bWait / 1000.0, gEnabled ? "on" : "off");
  bStart = 0;
  return r;
}

// ---------- recorder: one line per second saying what the game is busy with ----------
static HANDLE gMain;
static BYTE *gText, *gTextEnd, *gImg;
static int is_ret(const BYTE *p) { // does a call instruction end right before p?
  if (p < gText + 7 || p >= gTextEnd) return 0;
  if (p[-5] == 0xe8 || (p[-6] == 0xff && (p[-5] == 0x15 || (p[-5] & 0xf8) == 0x90))) return 1;
  return (p[-2] == 0xff && (p[-1] & 0xf8) == 0xd0) || (p[-3] == 0xff && (p[-2] & 0xf8) == 0x50);
}
// Copies the top of the main thread's stack while it is suspended (no locks taken in that window),
// then lists the addresses in XCom2.exe that look like return addresses.
static void stack_of_main(char *out, size_t cap) {
  static BYTE copy[24 * 1024]; SIZE_T n = 0; CONTEXT c; c.ContextFlags = CONTEXT_CONTROL; out[0] = 0;
  if (SuspendThread(gMain) == (DWORD)-1) return;
  if (GetThreadContext(gMain, &c)) {
    MEMORY_BASIC_INFORMATION m;
    if (VirtualQuery((void *)c.Rsp, &m, sizeof m)) {
      n = (BYTE *)m.BaseAddress + m.RegionSize - (BYTE *)c.Rsp;
      if (n > sizeof copy) n = sizeof copy;
      memcpy(copy, (void *)c.Rsp, n);
    }
  }
  ResumeThread(gMain);
  if (!n) return;
  size_t len = 0; int found = 0;
  BYTE *ip = (BYTE *)c.Rip;
  if (ip >= gText && ip < gTextEnd) len += snprintf(out + len, cap - len, " @%x", (unsigned)(ip - gImg));
  for (SIZE_T i = 0; i + 8 <= n && found < 14 && len + 12 < cap; i += 8) {
    BYTE *v; memcpy(&v, copy + i, 8);
    if (is_ret(v)) { len += snprintf(out + len, cap - len, " %x", (unsigned)(v - gImg)); found++; }
  }
}
static ULONGLONG ft(FILETIME f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static DWORD WINAPI recorder(LPVOID unused) {
  IO_COUNTERS io, io0 = {0}; FILETIME a, b, k, u; ULONGLONG cpu0 = 0, all0 = 0;
  LONG f0 = 0; LONG64 w0 = 0, i0 = 0; char st[256];
  GetProcessIoCounters(GetCurrentProcess(), &io0);
  for (;;) {
    Sleep(1000);
    GetProcessIoCounters(GetCurrentProcess(), &io);
    GetThreadTimes(gMain, &a, &b, &k, &u); ULONGLONG cpu = ft(k) + ft(u);
    GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u); ULONGLONG all = ft(k) + ft(u);
    LONG f = gFrames; LONG64 w = gWorkUs, i = gWaitUs;
    stack_of_main(st, sizeof st);
    logf_("R frames=%ld queue=%d work=%lld wait=%lld read=%.1fMB/%llu cpu=%llu/%llu |%s",
          f - f0, gPending ? *gPending : -1, (w - w0) / 1000, (i - i0) / 1000,
          (io.ReadTransferCount - io0.ReadTransferCount) / 1048576.0,
          io.ReadOperationCount - io0.ReadOperationCount,
          (cpu - cpu0) / 10000, (all - all0) / 10000, st);
    f0 = f; w0 = w; i0 = i; io0 = io; cpu0 = cpu; all0 = all;
  }
  return 0;
}
static void start_recorder(BYTE *img, DWORD mainThread) {
  IMAGE_NT_HEADERS64 *nt = (void *)(img + ((IMAGE_DOS_HEADER *)img)->e_lfanew);
  IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);   // first section = .text
  gImg = img; gText = img + s->VirtualAddress; gTextEnd = gText + s->Misc.VirtualSize;
  gMain = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, mainThread);
  if (gMain) CloseHandle(CreateThread(NULL, 0, recorder, NULL, 0, NULL));
}

static int same(const BYTE *p, const char *hex) {
  for (; *hex; hex += 2, p++) { unsigned v; sscanf(hex, "%2x", &v); if (*p != v) return 0; }
  return 1;
}
static BYTE *alloc_near(BYTE *base, SIZE_T image) {
  for (BYTE *a = base + ((image + 0xffff) & ~(SIZE_T)0xffff); a < base + 0x70000000; a += 0x10000) {
    BYTE *p = VirtualAlloc(a, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (p) return p;
  }
  return NULL;
}
static void absjmp(BYTE *at, const void *to) { // jmp qword [rip+0] ; <address>
  at[0] = 0xff; at[1] = 0x25; memset(at + 2, 0, 4); memcpy(at + 6, &to, 8);
}
// ---------- RequestResources loop ----------
// For every object in the campaign history the game deep-copies the whole list of asset names into a
// temporary, lets the object's script event append to it, then deep-copies it all back. Here the
// temporary starts empty, and only names not already in the main list are moved over.
#define RVA_RES     0x00b050b0u  // the native function
#define RVA_RESVT   0x016eb108u  // its only reference: a table slot
#define RVA_COPYIN  0x00b0514au  // call: temp = list
#define RVA_COPYOUT 0x00b05184u  // call: list = temp
#define RVA_ARRCOPY 0x0009f900u  // TArray<FString> assignment
#define RVA_REALLOC 0x000fd9c0u  // appRealloc(ptr, bytes, alignment)
typedef struct { wchar_t *d; int num, max; } Arr;   // FString and TArray share this layout
static void *(*gRealloc)(void *, unsigned, unsigned);
static void (*gRes)(void *);
static int gFixRes = 1;
static unsigned gCalls, gOffered;

static void merge_new(Arr *list, Arr *temp) {
  Arr *t = (Arr *)temp->d;
  gCalls++; gOffered += temp->num;
  for (int i = 0; i < temp->num; i++) {
    Arr *l = (Arr *)list->d; int j;
    for (j = 0; j < list->num; j++)       // FString comparison in this engine ignores case
      if (l[j].num == t[i].num && (!t[i].num || !_wcsicmp(l[j].d, t[i].d))) break;
    if (j < list->num) continue;          // duplicate: the game frees it with the temporary
    if (list->num == list->max) {
      int cap = list->max + list->max / 2 + 64;
      list->d = gRealloc(list->d, cap * sizeof(Arr), 8); list->max = cap;
    }
    ((Arr *)list->d)[list->num++] = t[i];
    memset(&t[i], 0, sizeof(Arr));        // moved: must not be freed with the temporary
  }
}
static void hRes(void *self) {
  Arr *list = (Arr *)((BYTE *)self + 0x9c);
  gCalls = gOffered = 0;
  double t = now_ms();
  gRes(self);
  double sec = (now_ms() - t) / 1000;
  if (gFixRes) logf_("resource list: %.1f s, %u objects, %u names offered, %d in final list", sec, gCalls, gOffered, list->num);
  else logf_("resource list: %.1f s, %d in final list (fix off)", sec, list->num);
}
static int calls(BYTE *base, unsigned site, unsigned target) {
  return base[site] == 0xe8 && base + site + 5 + *(int *)(base + site + 1) == base + target;
}
static void patch(BYTE *at, const void *bytes, size_t n) {
  DWORD old; VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old); memcpy(at, bytes, n);
  VirtualProtect(at, n, old, &old); FlushInstructionCache(GetCurrentProcess(), at, n);
}
static void install_resfix(BYTE *base, BYTE *stub) {
  void **slot = (void **)(base + RVA_RESVT);
  if (*slot != base + RVA_RES || !same(base + RVA_RES, "488bc457415441554156415748")
      || !calls(base, RVA_COPYIN, RVA_ARRCOPY) || !calls(base, RVA_COPYOUT, RVA_ARRCOPY)) {
    logf_("resource loop does not match: not patched"); return;
  }
  gRes = (void (*)(void *))*slot;
  gRealloc = (void *)(base + RVA_REALLOC);
  if (gFixRes) {
    static const BYTE nop5[5] = {0x0f, 0x1f, 0x44, 0x00, 0x00};
    absjmp(stub + 64, (void *)merge_new);
    BYTE call[5] = {0xe8}; int rel = (int)(stub + 64 - (base + RVA_COPYOUT + 5));
    memcpy(call + 1, &rel, 4);
    patch(base + RVA_COPYIN, nop5, 5);
    patch(base + RVA_COPYOUT, call, 5);
  }
  void *h = (void *)hRes;
  patch((BYTE *)slot, &h, sizeof h);
  logf_("resource loop: %s", gFixRes ? "fixed" : "timed only");
}

// ---------- experiment: 3D world drawing on/off ----------
#define RVA_RENDER   0x007b6de0u  // BeginRenderingViewFamily(canvas, viewFamily)
#define RVA_CALL1    0x00559e68u  // its two call sites in the viewport draw function
#define RVA_CALL2    0x0055a4cdu
#define RVA_DRAWTILE 0x00710d60u  // the engine's own tile drawing, as used for its black bars
#define RVA_FLUSH_C  0x00715e10u  // canvas flush
static double gSceneMax = 60000.0;   // the picture always comes back after SceneTimeoutSec
typedef void (*Render_t)(void *, void *);
typedef void (*Tile_t)(void *, float, float, float, float, float, float, float, float, const float *, void *, int);
typedef void (*CFlush_t)(void *, int);
static Render_t gRender;
static Tile_t gTile;
static CFlush_t gCFlush;
static volatile int gSceneOff;
static double gSceneStart;
static unsigned gSceneFrames;

static void hRender(void *canvas, void *family) {
  static const float black[4] = {0, 0, 0, 1};
  if (!gSceneOff) { gRender(canvas, family); return; }
  gTile(canvas, 0, 0, 8192, 8192, 0, 0, 1, 1, black, NULL, 0);
  gCFlush(canvas, 0);                  // so that menus and text drawn afterwards stay on top
}
static BYTE gKeyPrev[256];
static void scene_set(int off, const char *why) {
  if (off == gSceneOff) return;
  gSceneOff = off;
  if (off) { gSceneStart = now_ms(); gSceneFrames = 0; for (int k = 1; k < 255; k++) gKeyPrev[k] = (GetAsyncKeyState(k) & 0x8000) != 0; logf_("3D drawing OFF (%s)", why); }
  else {
    double sec = (now_ms() - gSceneStart) / 1000;
    logf_("3D drawing ON (%s): was off %.1f s, %.1f frames per second", why, sec, sec > 0 ? gSceneFrames / sec : 0);
  }
}
static void logtap_install(void);
static void scene_frame(void) {        // once per frame
  static int was, tapDone;
  if (!tapDone) { tapDone = 1; if (gSceneAuto) logtap_install(); }
  DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
  int fg = pid == GetCurrentProcessId();
  int down = gSceneKey && fg && (GetAsyncKeyState(gSceneKey) & 0x8000) != 0;
  if (down && !was) scene_set(!gSceneOff, "key");
  was = down;
  if (gSceneOff) {
    gSceneFrames++;
    // any new key press or click brings the picture back (keys already held when it went off are ignored)
    if (fg) for (int k = 1; k < 255; k++) {
      int d = (GetAsyncKeyState(k) & 0x8000) != 0;
      if (d && !gKeyPrev[k] && k != gSceneKey) { scene_set(0, "key or click"); break; }
      gKeyPrev[k] = (BYTE)d;
    }
    if (now_ms() - gSceneStart > gSceneMax) scene_set(0, "time limit");
  }
}
// ---------- watching the game's log ----------
// All log lines pass through the log device's Serialize(text, event), the second slot of its vtable.
#define RVA_GLOG  0x01b343a0u   // pointer to the log device
#define RVA_GWARN 0x01dde720u   // pointer to the warning device (used for some lines)
typedef void (*Ser_t)(void *, const wchar_t *, int);
static Ser_t gSerA, gSerB;
static volatile int gArmed;     // a mission-start load (tactical LoadMap) is under way
static double gOctMs; static unsigned gOctLines;
static void log_line(const wchar_t *m) {
  if (!m || !gSceneAuto) return;
  switch (m[0]) {
  case L'L':
    if (!wcsncmp(m, L"LoadMap: ", 9)) {
      int tactical = wcsstr(m, L"XComTacticalGame") && !wcsstr(m, L"LoadingSave");
      gArmed = tactical;
      if (!tactical && gSceneOff) scene_set(0, "another map");
    }
    break;
  case L'-':
    if (!wcsncmp(m, L"--- LOADING MOVIE TIME", 22)) { if (gArmed) { gArmed = 0; scene_set(1, "interior shown"); } }
    else if (!wcsncmp(m, L"--- LOADING MOVIE START", 23)) { gArmed = 0; if (gSceneOff) scene_set(0, "new loading screen"); }
    break;
  case L'F':
    if (!wcsncmp(m, L"Finished building visibility map.", 33)) {
      gArmed = 0;                      // ready before the movie ended (e.g. Avenger defence): nothing to hide
      if (gSceneOff) scene_set(0, "map ready");
      if (gOctLines) logf_("octree warnings so far in this load: %u lines, %.2f s spent writing them", gOctLines, gOctMs / 1000);
      gOctLines = 0; gOctMs = 0;
    }
    break;
  }
}
static void hSerA(void *self, const wchar_t *m, int ev) {
  if (m && m[0] == L'O' && !wcsncmp(m, L"Octree Warning", 14)) {   // measure what these lines cost to write
    double t = now_ms(); gSerA(self, m, ev); gOctMs += now_ms() - t; gOctLines++; return;
  }
  gSerA(self, m, ev); log_line(m);
}
static void hSerB(void *self, const wchar_t *m, int ev) { gSerB(self, m, ev); log_line(m); }
static BYTE *gTapBase;
static void tap_one(void *dev, int which) {
  if (!dev) return;
  void **vt = *(void ***)dev;
  if (!vt) return;
  void **slot = vt + 1;
  if (*slot == (void *)hSerA || *slot == (void *)hSerB) return;       // already hooked
  void *h;
  if (which == 0) { gSerA = (Ser_t)*slot; h = (void *)hSerA; } else { gSerB = (Ser_t)*slot; h = (void *)hSerB; }
  patch((BYTE *)slot, &h, sizeof h);
  logf_("log tap %d installed", which);
}
static void logtap_install(void) {
  tap_one(*(void **)(gTapBase + RVA_GLOG), 0);
  tap_one(*(void **)(gTapBase + RVA_GWARN), 1);
}

static void install_scene(BYTE *base, BYTE *stub) {
  if (!calls(base, RVA_CALL1, RVA_RENDER) || !calls(base, RVA_CALL2, RVA_RENDER)
      || !same(base + RVA_RENDER, "488bc4554156415748")) {
    logf_("render calls do not match: 3D switch not installed"); gSceneKey = 0; return;
  }
  gTapBase = base;
  gRender = (Render_t)(void *)(base + RVA_RENDER);
  gTile = (Tile_t)(void *)(base + RVA_DRAWTILE);
  gCFlush = (CFlush_t)(void *)(base + RVA_FLUSH_C);
  absjmp(stub + 96, (void *)hRender);
  unsigned sites[2] = {RVA_CALL1, RVA_CALL2};
  for (int i = 0; i < 2; i++) {
    int rel = (int)(stub + 96 - (base + sites[i] + 5));
    patch(base + sites[i] + 1, &rel, 4);
  }
  logf_("3D switch installed: key %d, automatic %s", gSceneKey, gSceneAuto ? "on" : "off");
}

// ---------- Octree warnings ----------
// FOctree::AddActor writes "Already In Octree" when a component is added twice, then removes and re-adds
// it anyway. The warning is diagnostic only; this skips building and writing it.
#define RVA_OCTWARN 0x00551187u  // jne to the code that continues without the warning
#define RVA_OCTDEST 0x00551232u
static int gSkipOct;
static void install_octree(BYTE *base) {
  BYTE *p = base + RVA_OCTWARN;
  if (p[0] != 0x0f || p[1] != 0x85 || p + 6 + *(int *)(p + 2) != base + RVA_OCTDEST
      || !same(base + 0x551181, "393d")) {
    logf_("octree warning code does not match: not patched"); return;
  }
  BYTE jmp[6] = {0x90, 0xe9}; memcpy(jmp + 2, p + 2, 4);      // nop; jmp <same target>
  patch(p, jmp, 6);
  logf_("octree warnings: skipped");
}

// returns 1 if hooked. base = start of the mapped XCom2.exe image
int install(BYTE *base) {
  LARGE_INTEGER f; QueryPerformanceFrequency(&f); gFreq = (double)f.QuadPart;
  IMAGE_NT_HEADERS64 *nt = (void *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
  if (nt->FileHeader.TimeDateStamp != EXE_STAMP
      || !same(base + RVA_PAL, "48895c24084c8944241855565741544155415641574883ec40")
      || !same(base + RVA_FLUSH, "0f57c933c9e8c5910000")
      || !same(base + RVA_WRAP, "4883ec38f30f100dbc6e200133c0448bc0")) {
    logf_("unknown XCom2.exe build (stamp %lu): nothing patched", nt->FileHeader.TimeDateStamp);
    return 0;
  }
  BYTE *stub = alloc_near(base, nt->OptionalHeader.SizeOfImage);
  if (!stub) { logf_("no memory near the exe: nothing patched"); return 0; }
  BYTE *target = base + RVA_PAL;
  absjmp(stub, (void *)hPal);
  memcpy(stub + 32, target, 5);          // mov [rsp+8], rbx
  absjmp(stub + 37, target + 5);
  gOrig = (Pal_t)(void *)(stub + 32);
  gPending = (volatile int *)(base + RVA_PENDING);
  gFrameRet = base + RVA_FRAMERET;
  int rel = (int)(stub - (target + 5));
  DWORD old;
  if (!VirtualProtect(target, 5, PAGE_EXECUTE_READWRITE, &old)) { logf_("VirtualProtect failed"); return 0; }
  target[0] = 0xe9; memcpy(target + 1, &rel, 4);
  VirtualProtect(target, 5, old, &old);
  FlushInstructionCache(GetCurrentProcess(), target, 5);
  install_resfix(base, stub);
  if (gSkipOct) install_octree(base);
  if (gSceneKey || gSceneAuto) install_scene(base, stub);
  logf_("XCOM 2 GOG load fix v1.1.1");
  logf_("hook installed: boost %s, %.0f ms per frame after %.0f ms of loading",
        gEnabled ? "on" : "off (measure only)", gBudget, gArm);
  return 1;
}

// ---------- local shader cache ----------
#define COOKED L"XComGame\\CookedPCConsole\\"
// copies each LocalShaderCache-*.upk from srcDir to dstDir when it is missing there or newer
static void sync_shaders(const WCHAR *srcDir, const WCHAR *dstDir) {
  WCHAR src[MAX_PATH * 2], dst[MAX_PATH * 2]; WIN32_FIND_DATAW f; WIN32_FILE_ATTRIBUTE_DATA d;
  _snwprintf(src, MAX_PATH * 2 - 1, L"%lsLocalShaderCache-*.upk", srcDir); src[MAX_PATH * 2 - 1] = 0;
  HANDLE h = FindFirstFileW(src, &f);
  if (h == INVALID_HANDLE_VALUE) { logf_("shader cache: nothing to copy from Documents (normal)"); return; }
  do {
    _snwprintf(src, MAX_PATH * 2 - 1, L"%ls%ls", srcDir, f.cFileName);
    _snwprintf(dst, MAX_PATH * 2 - 1, L"%ls%ls", dstDir, f.cFileName); dst[MAX_PATH * 2 - 1] = 0;
    if (GetFileAttributesExW(dst, GetFileExInfoStandard, &d) && CompareFileTime(&f.ftLastWriteTime, &d.ftLastWriteTime) <= 0)
      logf_("shader cache: %ls is up to date", f.cFileName);
    else if (CopyFileW(src, dst, FALSE))
      logf_("shader cache: copied %ls (%lu bytes) to the install folder", f.cFileName, f.nFileSizeLow);
    else logf_("shader cache: could not copy %ls (error %lu)", f.cFileName, GetLastError());
  } while (FindNextFileW(h, &f));
  FindClose(h);
}
// Documents folder from the registry (avoids loading shell32 from DllMain)
static int documents(WCHAR *out, DWORD chars) {
  WCHAR raw[MAX_PATH]; DWORD n = sizeof raw;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
                   L"Personal", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, raw, &n)) return 0;
  DWORD r = ExpandEnvironmentStringsW(raw, out, chars);
  return r && r <= chars;
}
// writes a folder to the log as UTF-8, hiding the user name behind %USERPROFILE%
static void log_folder(const char *what, const WCHAR *p) {
  WCHAR prof[MAX_PATH]; char u8[MAX_PATH * 6]; const char *mask = "";
  DWORD n = GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH);
  if (n && n < MAX_PATH && !_wcsnicmp(p, prof, n) && p[n] == L'\\') { p += n; mask = "%USERPROFILE%"; }
  if (!WideCharToMultiByte(CP_UTF8, 0, p, -1, u8, sizeof u8, NULL, NULL)) u8[0] = 0;
  logf_("shader cache: %s %s%s", what, mask, u8);
}
static void shader_fix(const WCHAR *exeDir) {   // exeDir ends in Binaries\Win64\ .
  WCHAR doc[MAX_PATH], src[MAX_PATH * 2], dst[MAX_PATH * 2];
  if (!documents(doc, MAX_PATH)) { logf_("shader cache: Documents folder not found"); return; }
  _snwprintf(src, MAX_PATH * 2 - 1, L"%ls\\My Games\\XCOM2\\" COOKED, doc); src[MAX_PATH * 2 - 1] = 0;
  _snwprintf(dst, MAX_PATH * 2 - 1, L"%ls..\\..\\" COOKED, exeDir); dst[MAX_PATH * 2 - 1] = 0;
  log_folder("looking in", src);
  log_folder("copying to", dst);
  sync_shaders(src, dst);
}

typedef HRESULT (WINAPI *DI8C_t)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);
HRESULT WINAPI DirectInput8Create(HINSTANCE h, DWORD v, REFIID r, LPVOID *o, LPUNKNOWN u) {
  static DI8C_t real;
  if (!real) {
    WCHAR p[MAX_PATH]; GetSystemDirectoryW(p, MAX_PATH); wcscat(p, L"\\dinput8.dll");
    HMODULE m = LoadLibraryW(p); real = m ? (DI8C_t)(void *)GetProcAddress(m, "DirectInput8Create") : NULL;
  }
  return real ? real(h, v, r, o, u) : E_FAIL;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID reserved) {
  if (why != DLL_PROCESS_ATTACH) return TRUE;
  DisableThreadLibraryCalls(inst);
  WCHAR dir[MAX_PATH], path[MAX_PATH];
  GetModuleFileNameW(inst, dir, MAX_PATH);
  WCHAR *s = wcsrchr(dir, L'\\'); if (s) s[1] = 0;
  wcscpy(path, dir); wcscat(path, L"loadfix.log"); gLog = _wfopen(path, L"w");
  wcscpy(path, dir); wcscat(path, L"loadfix.ini");
  gEnabled = GetPrivateProfileIntW(L"loadfix", L"Enabled", 1, path);
  int b = GetPrivateProfileIntW(L"loadfix", L"BudgetMs", 50, path);
  int a = GetPrivateProfileIntW(L"loadfix", L"ArmMs", 250, path);
  gBudget = b < 5 ? 5 : b > 200 ? 200 : b;
  gArm = a < 0 ? 0 : a > 10000 ? 10000 : a;
  int idle = GetPrivateProfileIntW(L"loadfix", L"IdleMs", 15, path);
  gIdle = idle < 0 ? 0 : idle > 200 ? 200 : idle;
  gFixRes = GetPrivateProfileIntW(L"loadfix", L"FixResources", 1, path);
  gSkipOct = GetPrivateProfileIntW(L"loadfix", L"SkipOctreeWarnings", 1, path);
  gSceneKey = GetPrivateProfileIntW(L"loadfix", L"SceneKey", 0, path);
  gSceneAuto = GetPrivateProfileIntW(L"loadfix", L"SceneAuto", 0, path);
  { int sec = GetPrivateProfileIntW(L"loadfix", L"SceneTimeoutSec", 60, path); gSceneMax = (sec < 20 ? 20 : sec > 300 ? 300 : sec) * 1000.0; }
  gDiag = GetPrivateProfileIntW(L"loadfix", L"Diag", 0, path);
  if (GetPrivateProfileIntW(L"loadfix", L"ShaderCacheFix", 1, path)) shader_fix(dir);
  timeBeginPeriod(1);
  HMODULE exe = GetModuleHandleW(NULL);
  if (install((BYTE *)exe) && gDiag) start_recorder((BYTE *)exe, GetCurrentThreadId());
  return TRUE;
}
