# tera-focusfix

A drop-in DLL for four TERA clients:

| Build | Client |
|---|---|
| `x86\dinput8.dll` | **32-bit TERA Classic, P31** (`LIVE-31.04`, `TERA.exe` 2.0.1.1) |
| `x86-focus\dinput8.dll` | **32-bit P33 (Akeron)**: alt-tab fix **only**, no performance patches |
| `x64\dinput8.dll` | **64-bit TERA, v115** (`Live-115.02`, `TERA.osto.exe` 1.0.8767) |
| `x64-winmm\winmm.dll` | **64-bit P100 (Phoenix)**: alt-tab fix **only**, loaded as `winmm.dll` |

What it does:

1. **Removes the freeze when you alt-tab back into the game** (windowed / borderless). All clients.
2. **More FPS in heavy scenes**: `renderkick` on the 32-bit client (up to ~10%), the `recorder`
   patch on the 64-bit client (an open replacement for Terarizer's main-thread patch).
3. **More FPS from Direct3D 9 (32-bit client)**: `statefilter` drops redundant state calls
   (+15%), and `uicache` draws the Scaleform HUD at 60 Hz instead of every frame (+17% with the
   normal HUD, ~+25% in dungeons, +36% with a big window like the skill window open).
4. **Makes the periodic garbage-collection stutter 5× rarer** (P31 and v115).

> **Akeron / P33:** use `tera-focusfix-p33-akeron.zip`, not the x86 one. Akeron already patches the
> renderer itself, and with the performance patches (2 and 3) on top the client crashes after a
> short while. The P33 DLL contains only point 1; the other code is not compiled in.

> **Phoenix / P100:** use `tera-focusfix-p100-phoenix.zip`. Phoenix ships its own `dinput8.dll`, which
> has to stay, so this build is a `winmm.dll` placed next to it. It contains only point 1. The Phoenix
> client is protected by an anti-cheat, and this DLL is not an official part of it: ask the Phoenix
> team if you are unsure whether it is allowed, and use it at your own risk.

`TERA.exe` is never modified on disk.

---

## What it does

### 1. Alt-tab freeze fix (all clients)
About one second after the game window regains focus, TERA looks for gamepads
(`IDirectInput8::EnumDevices(DI8DEVCLASS_GAMECTRL)` plus `GetDeviceStatus` for 4 gamepad slots),
on the game thread. To answer that, Windows opens **every HID device** in the system. A single slow
device (on the test PC: a keyboard's vendor HID interface) freezes the whole game.

The DLL caches the device list and the failed status queries, so later calls return instantly.
When Windows reports that a device was plugged in or removed, the caches are dropped, so gamepad
hot-plugging still works.

| | before | after |
|---|---|---|
| 32-bit client: freeze after tabbing back in | 650–715 ms | none (longest frame ~30 ms) |
| 64-bit v115 client: gamepad search on re-activation | 454 ms | 0.00 ms (from cache) |
| 64-bit P100 client (Phoenix): gamepad search on re-activation | 407 ms | 0.00 ms (from cache) |

The first search after the game starts, and the first one after a device was plugged in or removed,
is still a real one.

### 2a. renderkick (32-bit client): up to ~10% more FPS in heavy scenes
The engine's render-command queue (`FRingBuffer::AllocationContext::Commit`) wakes the render
thread with a `SetEvent` system call **after every single render command**: about 1.4 million times
per second, almost always on an event that is already signaled. The DLL gives only that one event
object its own vtable, so redundant wake-ups are skipped. The render thread checks the queue before
it sleeps anyway, and every time it returns from waiting the state is reset, so no wake-up can
get lost.

Measured: 99.99% of those syscalls removed. How much FPS that gives depends on the game thread's load,
because the saved time only shows up when the game thread is the bottleneck:

| Scene (alternating ON/OFF A/B test) | FPS without → with | Gain |
|---|---|---|
| Dungeon boss fight (usually dips to 60–70 FPS) | 149 → 165 avg | **+10.5%** |
| Busy open-world area | 148 → 151 | +2% (within noise) |
| Light scene | 223 → 227 | +1.6% (within noise) |

So it helps most where FPS drops the most, and it never costs FPS. (The 64-bit client has no such
syscall storm, so this patch is 32-bit only. The P33 client has the same saving built in.)

### 2b. recorder (64-bit client): less work on the game thread
Two engine functions log into a 64-slot diagnostic ring buffer, and on every call they build an
empty 624-byte record and copy it into the slot (~1.2 KB of memory work per call). A 2-byte
`jmp short` skips the fill and copy; the slot is still taken, just not refilled. The 2-byte write is
atomic (hot-patch style) and can be switched off live with `recorder.off`.

Measured: the recorder's share of game-thread samples drops from **5.5% to 1.2%**. This is the
same kind of patch as Terarizer's "record-enter", re-found for the v115 build, because Terarizer's
fixed addresses don't match it.

### 2c. statefilter (32-bit client): redundant Direct3D 9 state calls dropped
The client is render-thread / driver bound, and ~88% of its `SetRenderState`, `SetSamplerState`,
`SetTexture`, shader, vertex-format and buffer calls set a value that is already active (about
35,000 per frame with the UI visible). The DLL keeps a copy of the current device state and only
forwards calls that change something. The copy is dropped on everything that can change state
behind its back (Reset, state blocks, `SetFVF`, `Draw*PrimitiveUP`, and every frame).

Only the device's vtable (heap data) is changed, no game code. The game's device is found without
calling into unknown objects: the DLL creates its own throw-away device, copies its vtable and looks
read-only for an object with a matching vtable. Under Vulkan (DXVK) or a `d3d9.dll` wrapper such as
ReShade the filter stays off (log: `not the system one`).

Measured (alternating ON/OFF A/B): **+15.5%**.

### 2d. uicache (32-bit client): the HUD is drawn at 60 Hz, not every frame
TERA's HUD (skill bar, chat, minimap, unit/party frames, buffs) is Autodesk Scaleform. It is redrawn
from scratch every frame with ~500–1,200 tiny draw calls, and hiding the UI (Ctrl+Z) nearly doubles
the FPS. The HUD is drawn in its own render-target segment on the back buffer, with two vertex
shaders that are used nowhere else in the frame, so the DLL can recognise it.

- 60 times per second (configurable) the HUD's draw calls go into an extra render texture instead
  of the back buffer, with the alpha channel set up to store coverage (premultiplied alpha). The
  texture is then blended onto the frame.
- In all other frames the HUD's draw calls are dropped and the stored texture is blended instead.
  State calls are never dropped, only draw calls.

Not affected: names above characters, damage numbers and other world-anchored text (drawn
elsewhere, still every frame). Ctrl+Z still hides the UI. Normal and additive blending composite
exactly; any other blend mode makes that frame fall back to direct drawing (logged as `fallbacks`).
One small difference: an additive glow that saturates over a very bright pixel and is then covered
by another HUD element clamps slightly later than when drawn directly.

| Scene (2560×1440) | FPS without → with | Gain |
|---|---|---|
| Town, normal HUD (alternating A/B) | 181 → 212 | **+16.9%** |
| Town, skill window (K) open | 108 → 147 | **+36%** |
| 30 min dungeon (from the log, estimated) | ~139 → 176 avg | ~+25% |

The gain shrinks as FPS approaches the refresh rate (at 60 FPS and below there is nothing to save);
`uicache_hz.value` lowers the rate for heavy fights, at the cost of a less smooth HUD.

### 3. gc_interval (P31 and v115): rarer GC stutter
Every 60 s the engine runs a garbage collection, which costs one long frame (22–60 ms instead of
~5 ms on the 32-bit client). The DLL raises `TimeBetweenPurgingPendingKillObjects` at runtime to
300 s (configurable). Only a value in memory changes, no code.

---

## Install
1. Download the ZIP for your client from [Releases](../../releases/latest), or build it yourself
   (see [Build](#build)):
   - 32-bit P31: `tera-focusfix-x86.zip`
   - 32-bit P33 (Akeron): `tera-focusfix-p33-akeron.zip`
   - 64-bit v115: `tera-focusfix-x64.zip`
   - 64-bit P100 (Phoenix): `tera-focusfix-p100-phoenix.zip`
2. Copy the DLL from it into the client's `Binaries` folder (next to the game exe). That is
   `winmm.dll` for Phoenix and `dinput8.dll` for all others.
3. Start the game normally. A log is written to `Binaries\focusfix.log`.

Uninstall: close the game and delete the DLL you copied. On Phoenix that is only `winmm.dll`; the
`dinput8.dll` there belongs to the server.

If the `Binaries` folder already contains a `dinput8.dll` from your server (some servers ship their
own client patch under that name), don't overwrite it: this DLL does not chain-load other
`dinput8.dll` patches. The `winmm.dll` build exists for that case, but it is only tested on Phoenix.

The DLL forwards every DirectInput call to the real system `dinput8.dll`. All game addresses are
checked against the expected bytes before anything is changed. On a client build the DLL does not
know, and on P33, the performance patches stay off (the log says why) and only the alt-tab fix runs.
For the 32-bit statefilter and uicache this check is newer than the v1.1.0 `x86` ZIP: that DLL
starts them on every 32-bit client, so do not use it on anything but P31.

## Options
Empty files (or a value) in the `Binaries` folder:

| File | Effect |
|---|---|
| `focusfix.off` | disable the DirectInput caches (alt-tab fix) |
| `perf.off` | disable all performance patches |
| `renderkick.off` | 32-bit: disable renderkick, toggled live (handy for A/B comparisons) |
| `statefilter.off` | 32-bit: disable the Direct3D 9 state filter, toggled live |
| `uicache.off` | 32-bit: disable the HUD cache, toggled live |
| `uicache_hz.value` | 32-bit: HUD redraws per second (10–240, default 60), read at start |
| `recorder.off` | 64-bit: disable the recorder patch, toggled live |
| `gc_interval.value` | GC interval in seconds (30–3600, default 300) |

A healthy log looks like (64-bit shown; the 32-bit one says `renderkick installed`, `statefilter
installed` and `uicache installed`, and once a minute prints statistics for each of them):
```
tera-focusfix loaded (64-bit, proxy mode)
perf: recorder installed (diagnostic record ring is no longer refilled on every call)
perf: gc_interval 60s -> 300s
dinput: hooks EnumA=ok EnumW=ok StatusA=ok StatusW=ok CreateA=ok CreateW=ok, cache ON
dinput: EnumDevicesW(type=4 flags=0x1) -> 0 devices from cache, 0.00 ms
```

The P33 (focus-only) DLL logs only this; there are no `perf:` lines. The Phoenix DLL says `64-bit,
winmm proxy mode, focus-only build` and has one more line, `winmm: 181 of 181 functions forwarded`:
```
tera-focusfix loaded (32-bit, proxy mode, focus-only build)
dinput: hooks EnumA=ok EnumW=ok StatusA=ok StatusW=ok CreateA=ok CreateW=ok, cache ON
dinput: EnumDevicesW(type=4 flags=0x1) -> 0 devices from cache, 0.00 ms
```

## Build
Requires Visual Studio 2019/2022 with the C++ x86/x64 tools. Run `build.cmd` to build everything, or
`build.cmd x86`, `x86-focus`, `x64` or `x64-winmm` for one variant:

```
build\x86\dinput8.dll           32-bit P31 client
build\x86-focus\dinput8.dll     32-bit, alt-tab fix only (P33/Akeron)
build\x64\dinput8.dll           64-bit v115 client
build\x64-winmm\winmm.dll       64-bit, alt-tab fix only, as winmm.dll (P100/Phoenix)
build\x64-winmm\test\          winmmtest.exe + stand-in dinput8.dll: copy winmm.dll next to them and
                                run it; checks all forwarded exports and times the gamepad search
build\<arch>\tools\inject.exe   load a DLL into a running client (testing without restart)
build\<arch>\tools\proxytest.exe  loads dinput8.dll from its own folder and enumerates twice
build\<arch>\tools\devtime.exe  times CreateDevice per input device (finds the slow one)
build\x86\tools\tsampler.exe    samples the 32-bit client's thread stacks around alt-tab
build\x86\tools\diag.dll        counts SetEvent/WaitForSingleObject calls per call site (injected)
build\x86\tools\d3dcount.dll    counts Direct3D 9 calls and redundant state calls per second (injected)
build\x86\tools\uiprobe.dll     dumps the frame's render-target segments to find the HUD (injected)
build\x86\tools\uiskip.dll      drops every second HUD frame for 70 s (upper bound of the gain; flickers)
build\x86\tools\d3dhost.exe     small D3D9 test target for the injected tools
build\x86\tools\uihost.exe      renders a TERA-like frame with the DLL loaded and saves a BMP
                                (run with and without uicache.off and compare the images)
```
`tools\scripts\` holds the Python measurement scripts (FPS via RivaTuner shared memory, A/B
benchmark, GC detection, frame-time spikes, memory dump, 64-bit profiler, UI on/off and
window open/close FPS phases, window capture).

## Layout
```
src/
  dllmain.cpp         entry point, dinput8 proxy exports, proxy vs injected mode
  dinput_cache.cpp    alt-tab fix (EnumDevices / GetDeviceStatus caches)
  renderkick.cpp      32-bit: render-thread wake-up deduplication
  statefilter.cpp     32-bit: redundant Direct3D 9 state call filter (+ device detection)
  uicache.cpp         32-bit: HUD drawn at a fixed rate and reused in between
  recorder.cpp        64-bit: skip the diagnostic record fill
  gc_interval.cpp     GC interval (both)
  perf.cpp            background thread applying/maintaining the performance patches
  client_x86.h        32-bit client profiles (P31, P33): addresses + byte signatures
  client_x86.cpp      recognises the running 32-bit client
  client_v115_x64.h   64-bit client RVAs + byte signatures
  log.cpp, mem.cpp    logging, memory and code-patch helpers
  dinput8.def         export table
  winmm_proxy.cpp     winmm.dll variant: forwards every export to the system winmm.dll
  winmm_stubs.asm, winmm.def   generated by tools/scripts/gen_winmm.py
  winmm.rc            version information of the winmm.dll variant
tools/                diagnostics used to find all of this
docs/ANALYSIS.md      how the problems were found, with measurements
```

## Anti-tamper protection is not touched
tera-focusfix does **not** disable, bypass or patch the client's anti-tampering / integrity checks.
Everything it changes is listed above: DirectInput vtables (the only change on P33 and P100), one event object's vtable (32-bit),
the Direct3D 9 device vtable (32-bit), one engine setting (both), and the 2-byte recorder jump
(64-bit, which the v115 client tolerates as-is). No code of the 32-bit client is modified. If a patch would need the protection switched off on some client build, that patch is
simply not offered for that build.

## Comparison with "Terarizer"
Terarizer is a closed-source 64-bit performance patch with fixed addresses for one specific 64-bit
client build (Patch 100.02). Its addresses match neither the 32-bit client nor the v115 client.
This project re-finds the useful parts per client: GC interval and the record-fill patch for v115.

One important difference: besides the advertised patches, Terarizer also **disables the client's
anti-tampering mechanism** (its "secfix" part). The release post doesn't mention this; it only
talks about "keeping the client stable". tera-focusfix deliberately leaves that out (see above).
See [docs/ANALYSIS.md](docs/ANALYSIS.md#terarizer) for a patch-by-patch comparison.
