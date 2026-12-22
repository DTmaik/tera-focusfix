// client_x86.h - addresses inside the 32-bit TERA clients this DLL knows (image base 0x400000, no ASLR)
//
//   P31  TERA.exe 2.0.1.1, "LIVE-31.04 EME #44"
//   P33  TERA.exe 2.0.1.1 (Akeron), 38 MB exe with an "akeron" section
//
// The running client is recognised by the exact bytes of the GC compare site in UWorld::Tick
// (they include the address of GEngine, so they differ per build). Every patch verifies its own
// bytes/values again before touching anything.
//
// Performance patches run only on a recognised client with perfPatches = true. P33 is recognised
// but excluded: Akeron patches the renderer itself, and with ours on top the client crashes after
// a short while. There, and on every unknown 32-bit build, only the alt-tab fix is active.
#pragma once
#include <windows.h>

namespace x86client {

// FEventWin vtable slots (thiscall methods, event handle at this+4)
constexpr int kEvTrigger = 2;  // SetEvent
constexpr int kEvReset = 3;    // ResetEvent
constexpr int kEvPulse = 4;    // PulseEvent
constexpr int kEvWaitMs = 5;   // WaitForSingleObject(h, ms) == 0   (retn 4)
constexpr int kEvWaitInf = 6;  // WaitForSingleObject(h, INFINITE)

constexpr DWORD kGcIntervalOfs = 0x314;  // UEngine::TimeBetweenPurgingPendingKillObjects (float), same in P31 and P33

// FRingBuffer::AllocationContext::Commit - ends with GRenderCommandBuffer.DataWrittenEvent->Trigger()
constexpr BYTE kCommitSig[] = {0x56, 0x8b, 0xf1, 0x83, 0x7e, 0x04, 0x00, 0x74, 0x3f,
                               0x8b, 0x16, 0x8b, 0x46, 0x08, 0x89, 0x42, 0x08};
constexpr DWORD kCommitTailOfs = 0x40;   // "mov ecx,[eax+18h]; mov eax,[ecx]; jmp [eax+8]" - a client-side hook puts a jmp here

struct Profile {
    const char *name;
    bool perfPatches;       // false = alt-tab fix only
    // gc_interval: UWorld::Tick  mov eax,[GEngine] / movss xmm0,[edi+184h] / movss xmm1,[eax+314h]
    DWORD gcCompareSite;
    BYTE gcCompareSig[21];
    DWORD gEnginePtr;
    // renderkick
    DWORD commitFn;
    DWORD renderRingEvent;  // &GRenderCommandBuffer.DataWrittenEvent (lazily created)
    DWORD feventVtbl;
    DWORD evSlot[7];        // expected FEventWin methods (slots 2..6 are checked)
};

constexpr Profile kProfiles[] = {
    {"P31", true,
     0x00c5dbe9,
     {0xa1, 0x7c, 0x7a, 0x13, 0x02, 0xf3, 0x0f, 0x10, 0x87, 0x84, 0x01, 0x00, 0x00, 0xf3, 0x0f, 0x10, 0x88, 0x14, 0x03, 0x00, 0x00},
     0x02137a7c,
     0x0065b6b0, 0x02135078 + 0x18, 0x01c54a98,
     {0, 0, 0x006a3080, 0x00695500, 0x0068f9d0, 0x006a3510, 0x0068b050}},
    {"P33", false,
     0x00c5ec69,
     {0xa1, 0x1c, 0x68, 0x15, 0x02, 0xf3, 0x0f, 0x10, 0x87, 0x84, 0x01, 0x00, 0x00, 0xf3, 0x0f, 0x10, 0x88, 0x14, 0x03, 0x00, 0x00},
     0x0215681c,
     0x0065c720, 0x02153e20 + 0x18, 0x01c6db10,
     {0, 0, 0x006a40f0, 0x00696570, 0x00690a40, 0x006a4580, 0x0068c0c0}},
};

// The profile of the running client, or nullptr (unknown build, or code still packed).
const Profile *detect();

} // namespace x86client
