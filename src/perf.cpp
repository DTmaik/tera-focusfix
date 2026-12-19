// perf.cpp - background thread that applies and maintains the performance patches
//
// The clients are packed; right after start their code may not be unpacked yet and the objects
// we need (render event, GEngine) may not exist. So every patch is retried for up to 3 minutes.
// Afterwards the thread handles the runtime switches, re-applies the GC interval if a config
// reload reset it, and (32-bit) logs renderkick statistics once a minute.
//
//   32-bit P31/P33    : renderkick (P31; P33 has it built in) + statefilter + uicache + gc_interval
//   64-bit v115 client: recorder   + gc_interval
#include "common.h"
#include "perf.h"

namespace {

const int kTickMs = 100;
const int kStartupTicks = 1800;  // 3 minutes

// One optional code/data patch with a runtime on/off file.
struct Feature {
    const char *name;
    const wchar_t *offFile;
    PatchResult (*install)();
    bool (*setEnabled)(bool);
    bool (*isEnabled)();
    const char *installedMsg;
    int retryTicks;            // how often install() is attempted while not ready
    bool active = false, done = false;

    void try_install(int tick) {
        if (done || tick % retryTicks) return;
        PatchResult r = install();
        if (r == kPatchApplied) { active = done = true; logf("perf: %s installed (%s)", name, installedMsg); }
        else if (r == kPatchNotNeeded) done = true;
        else if (r == kPatchMismatch || tick >= kStartupTicks) {
            done = true;
            logf("perf: %s NOT installed (%s)", name, r == kPatchMismatch ? "client build differs or already patched" : "client did not become ready in time");
        }
    }
    void follow_switch() {
        if (!active) return;
        bool want = !flag_file(offFile);
        if (want != isEnabled() && setEnabled(want)) logf("perf: %s %s", name, want ? "ON" : "OFF (off-file present)");
    }
};

#if defined(_M_IX86)
bool rk_set(bool on) { renderkick_enable(on); return true; }
Feature g_features[] = {
    {"renderkick", L"renderkick.off", renderkick_install, rk_set, renderkick_enabled, "redundant render-thread wake-ups are skipped", 1},
    {"statefilter", L"statefilter.off", statefilter_install, statefilter_enable, statefilter_enabled, "redundant Direct3D 9 state calls are dropped", 50},
    {"uicache", L"uicache.off", uicache_install, uicache_enable, uicache_enabled, "the HUD is redrawn at a fixed rate and reused in between", 10},
};
#else
Feature g_features[] = {
    {"recorder", L"recorder.off", recorder_install, recorder_enable, recorder_enabled, "diagnostic record ring is no longer refilled on every call", 1},
};
#endif

DWORD WINAPI perf_thread(LPVOID) {
    if (flag_file(L"perf.off")) { logf("perf: perf.off present - no performance patches"); return 0; }

    const float gcWant = gc_interval_setting();
    PatchResult gc = kPatchNotReady;
    bool gcFailLogged = false;
#if defined(_M_IX86)
    LONG lastFired = 0, lastSkipped = 0, lastCalls = 0, lastDropped = 0;
#endif
    DWORD statsT0 = GetTickCount();

    for (int tick = 0;; tick++) {
        Sleep(kTickMs);
        for (Feature &f : g_features) f.try_install(tick);

        if (gc == kPatchNotReady || (gc == kPatchApplied && tick % 100 == 0)) {   // re-check every 10 s
            gc = gc_interval_apply(gcWant);
            if (gc == kPatchMismatch && tick < kStartupTicks) gc = kPatchNotReady;  // code may still be packed
            else if (gc == kPatchMismatch && !gcFailLogged) { gcFailLogged = true; logf("perf: gc_interval NOT applied (client build differs)"); }
        }

        if (tick % 5) continue;
        for (Feature &f : g_features) f.follow_switch();
        if (GetTickCount() - statsT0 < 60000) continue;
        statsT0 = GetTickCount();
        {   // address space once a minute: after a crash/freeze the log shows how full it was
            unsigned long long used, freeB, largest;
            address_space_stats(&used, &freeB, &largest);
            logf("mem: address space used %llu MB, free %llu MB, largest free block %llu MB", used >> 20, freeB >> 20, largest >> 20);
        }
#if defined(_M_IX86)
        {
            if (g_features[0].active) {
                LONG fired, skipped;
                renderkick_stats(&fired, &skipped);
                logf("perf: last 60s render wake-ups: %ld syscalls, %ld skipped", fired - lastFired, skipped - lastSkipped);
                lastFired = fired; lastSkipped = skipped;
            }
            if (g_features[1].active) {
                LONG calls, dropped;
                statefilter_stats(&calls, &dropped);
                LONG c = calls - lastCalls, d = dropped - lastDropped;
                logf("perf: last 60s D3D9 state calls: %ld, dropped %ld (%.0f%%)", c, d, c ? d * 100.0 / c : 0.0);
                lastCalls = calls; lastDropped = dropped;
            }
            if (g_features[2].active) {
                static LONG lr, lu, ld, lf, lo;
                LONG r, u, d, f, o;
                uicache_stats(&r, &u, &d, &f, &o);
                logf("perf: last 60s HUD: %ld redraws, %ld reused frames, %ld draw calls saved, %ld fallbacks, %ld split", r - lr, u - lu, d - ld, f - lf, o - lo);
                lr = r; lu = u; ld = d; lf = f; lo = o;
            }
        }
#endif
    }
}

} // namespace

void perf_start() { CloseHandle(CreateThread(nullptr, 0, perf_thread, nullptr, 0, nullptr)); }
