// perf.h - performance patches (addresses in client_x86.h / client_v115_x64.h)
#pragma once
#include <windows.h>

// Result of an install/apply attempt
enum PatchResult { kPatchNotReady = 0, kPatchApplied = 1, kPatchMismatch = -1,
                   kPatchNotNeeded = 2 };  // the client already does this itself (install() logged why)

// gc_interval.cpp (both clients)
float gc_interval_setting();             // from gc_interval.value, default 300 s
PatchResult gc_interval_apply(float seconds);

#if defined(_M_IX86)
// renderkick.cpp (32-bit clients, see client_x86.h)
PatchResult renderkick_install();
void renderkick_enable(bool on);
bool renderkick_enabled();
void renderkick_stats(LONG *syscalls, LONG *skipped);

// statefilter.cpp (32-bit clients, Direct3D 9)
PatchResult statefilter_install();
bool statefilter_enable(bool on);
bool statefilter_enabled();
void statefilter_stats(LONG *calls, LONG *skipped);

// uicache.cpp (32-bit clients, Direct3D 9, needs statefilter's device)
PatchResult uicache_install();
bool uicache_enable(bool on);
bool uicache_enabled();
void uicache_stats(LONG *refreshes, LONG *reuses, LONG *dropped, LONG *fallbacks, LONG *foreign);
#endif

#if defined(_M_X64)
// recorder.cpp (64-bit v115 client)
PatchResult recorder_install();
bool recorder_enable(bool on);
bool recorder_enabled();
#endif
