// Raidou (SLUS-214.31, v1.00) game overrides for PS2Recomp's runtime. Our own code (GPL-3.0); no game code here.
//
// Linked into ps2xRuntime/src/runner (the file name starts with "zz_" so the runner's unity build adds it to its
// last batch and an edit here rebuilds only that batch). Matched by ELF name, entry point and CRC32, so it never
// applies to another game or build. NOTES.md says why each binding exists.

#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_syscalls.h"
#include "runtime/ee_scheduler.h"
#include "runtime/gs/gs_widescreen.h" // RAIDOU: 16:9 mode (PS2X_WIDESCREEN)

namespace ps2_syscalls // runtime/src/lib/Kernel/Syscalls/RPC.h (not on the runner's include path)
{
    uint32_t iopEeRpcNextRequest(uint8_t *rdram, uint32_t queueAddress);
    void iopEeRpcExec(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t serverAddress, uint32_t resumePc);
}

#include <cstdio>
#include <string>
#include <array>
#include <cstring>
#include <unordered_map>

namespace
{
    // _sceSifSendCmd (0x00395DF8), the game's internal send behind sceSifSendCmd / isceSifSendCmd:
    // (cid, mode, packet, psize, src_extra, dest_extra, size_extra) in a0-a3, t0-t2. The analyzer bound it straight to
    // the runtime's sceSifSendCmd, whose arguments start one register earlier (no mode), so shift them down first.
    void raidouSifSendCmdMode(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        ctx->pc = getRegU32(ctx, 31);
        SET_GPR_U32(ctx, 5, getRegU32(ctx, 6));  // packet
        SET_GPR_U32(ctx, 6, getRegU32(ctx, 7));  // psize
        SET_GPR_U32(ctx, 7, getRegU32(ctx, 8));  // src_extra
        SET_GPR_U32(ctx, 8, getRegU32(ctx, 9));  // dest_extra
        SET_GPR_U32(ctx, 9, getRegU32(ctx, 10)); // size_extra
        ps2_syscalls::sceSifSendCmd(rdram, ctx, runtime);
    }

    // File-load trace (DEBUG): the game's file reader (0x0036C330) with the request's path. Cheap; shows boot
    // progress in the log. Remove once the game boots reliably.
    PS2Runtime::RecompiledFunction g_dbgFileRead = nullptr;
    uint32_t dbgWord(uint8_t *rdram, uint32_t address)
    {
        const uint8_t *p = getConstMemPtr(rdram, address);
        return p ? *reinterpret_cast<const uint32_t *>(p) : 0u;
    }
    std::string dbgString(uint8_t *rdram, uint32_t address)
    {
        std::string out;
        for (uint32_t i = 0; i < 96; ++i)
        {
            const uint8_t *p = getConstMemPtr(rdram, address + i);
            if (!p || *p == 0)
                break;
            out.push_back(static_cast<char>(*p));
        }
        return out;
    }
    void dbgFileReadHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        // Every new file is logged; repeated chunk reads of the same file only every 50th time.
        static std::string s_last;
        static int s_repeats = 0;
        const std::string name = dbgString(rdram, dbgWord(rdram, getRegU32(ctx, 16) + 0x10));
        s_repeats = name == s_last ? s_repeats + 1 : 0;
        s_last = name;
        if (s_repeats % 50 == 0)
            std::fprintf(stderr, "[raidou] load %s -> 0x%08X (0x%X bytes) thread=%d ra=0x%08X%s\n", name.c_str(), getRegU32(ctx, 4),
                         getRegU32(ctx, 5), runtime->eeScheduler().currentThreadId(), getRegU32(ctx, 31),
                         s_repeats ? " (repeat)" : "");
        const uint32_t dest = getRegU32(ctx, 4), size = getRegU32(ctx, 5);
        g_dbgFileRead(rdram, ctx, runtime);
        // DEBUG: PS2X_DUMP_LOAD=<substring> saves the first chunk of each matching file as run/load_<n>.bin.
        static const char *s_dumpMatch = std::getenv("PS2X_DUMP_LOAD");
        if (s_dumpMatch && s_repeats == 0 && name.find(s_dumpMatch) != std::string::npos)
        {
            static int s_dumped = 0;
            if (const uint8_t *p = getConstMemPtr(rdram, dest); p && size <= 0x100000u && s_dumped < 8)
            {
                char file[64];
                std::snprintf(file, sizeof(file), "load_%d.bin", s_dumped++);
                if (std::FILE *f = std::fopen(file, "wb"))
                {
                    std::fwrite(p, 1, size, f);
                    std::fclose(f);
                    std::fprintf(stderr, "[raidou] dumped %s to %s\n", name.c_str(), file);
                }
            }
        }
    }

    // DEBUG (PS2X_HEAP_CHECK=1): the game's small-block heap, alloc 0x00356948 (a0 = size) and free 0x00356A28
    // (a0 = block). Keeps the live set host-side and logs a block handed out while live or freed while not live,
    // with the block's last events (alloc/free, size, caller ra, EE thread, vblank tick). Found because two live
    // objects shared one block at encounter starts (record from 0x21CCC0 and an object initialised by 0x1DD088).
    PS2Runtime::RecompiledFunction g_heapAlloc = nullptr;
    PS2Runtime::RecompiledFunction g_heapFree = nullptr;
    struct HeapEvent
    {
        uint64_t tick = 0;
        uint32_t ra = 0;
        uint32_t size = 0;
        int thread = 0;
        char kind = 0; // 'A' alloc, 'F' free
    };
    struct HeapBlock
    {
        bool live = false;
        uint32_t size = 0;
        std::array<HeapEvent, 6> events{};
        uint32_t count = 0;
        std::array<uint32_t, 48> freeStack{}; // code-range words on the stack at the last free (return addresses)
    };
    std::unordered_map<uint32_t, HeapBlock> g_heapBlocks;
    uint32_t g_heapReports[3] = {};
    uint64_t g_heapAllocs = 0, g_heapFrees = 0;
    bool g_heapTracking = false;
    std::unordered_map<int, std::pair<uint32_t, uint32_t>> g_heapPendingAlloc; // thread -> (size, caller ra)
    void heapStats(PS2Runtime *runtime)
    {
        static uint64_t s_lastTick = 0;
        const uint64_t tick = runtime->eeScheduler().currentVSyncTick();
        if (tick - s_lastTick >= 600u)
        {
            s_lastTick = tick;
            size_t live = 0;
            for (const auto &[addr, b] : g_heapBlocks)
                live += b.live ? 1u : 0u;
            std::fprintf(stderr, "[heap] tick %llu: %llu allocs, %llu frees, %zu live\n", static_cast<unsigned long long>(tick),
                         static_cast<unsigned long long>(g_heapAllocs), static_cast<unsigned long long>(g_heapFrees), live);
        }
    }

    void heapPush(HeapBlock &block, char kind, uint32_t ra, uint32_t size, PS2Runtime *runtime)
    {
        HeapEvent &e = block.events[block.count++ % block.events.size()];
        e.kind = kind;
        e.ra = ra;
        e.size = size;
        e.thread = runtime->eeScheduler().currentThreadId();
        e.tick = runtime->eeScheduler().currentVSyncTick();
    }

    void heapReport(const char *what, uint32_t addr, const HeapBlock &block, uint32_t ra, uint32_t size, PS2Runtime *runtime)
    {
        const int kind = what[0] == 'A' ? 0 : (std::strstr(what, "FREED") ? 1 : 2);
        if (++g_heapReports[kind] > 30u)
            return;
        std::fprintf(stderr, "[heap] %s block=0x%08X size=0x%X ra=0x%08X thread=%d tick=%llu; history (oldest first):\n", what, addr,
                     size, ra, runtime->eeScheduler().currentThreadId(),
                     static_cast<unsigned long long>(runtime->eeScheduler().currentVSyncTick()));
        const uint32_t n = block.count < block.events.size() ? block.count : static_cast<uint32_t>(block.events.size());
        for (uint32_t i = 0; i < n; ++i)
        {
            const HeapEvent &e = block.events[(block.count - n + i) % block.events.size()];
            std::fprintf(stderr, "[heap]    %c size=0x%X ra=0x%08X thread=%d tick=%llu\n", e.kind, e.size, e.ra, e.thread,
                         static_cast<unsigned long long>(e.tick));
        }
        if (g_ps2WriteShadowPc) // last writer of the block's first words (+8 = the free-list link)
        {
            uint8_t *rdram = runtime->memory().getRDRAM();
            for (uint32_t off = 0; off < 0x10u; off += 4u)
            {
                const uint32_t w = (addr + off) >> 2;
                uint32_t value = 0;
                std::memcpy(&value, rdram + addr + off, 4u);
                std::fprintf(stderr, "[heap]    +%02X = %08X by %08X tick %u" "\n", off, value, g_ps2WriteShadowPc[w],
                             g_ps2WriteShadowTick[w]);
            }
        }
    }

    // Heap init (0x00356B88, from system init 0x00356430): everything allocated before it is gone.
    PS2Runtime::RecompiledFunction g_heapInit = nullptr;
    void heapInitHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        std::fprintf(stderr, "[heap] init at tick %llu (%zu blocks tracked before)" "\n",
                     static_cast<unsigned long long>(runtime->eeScheduler().currentVSyncTick()), g_heapBlocks.size());
        g_heapBlocks.clear();
        g_heapInit(rdram, ctx, runtime);
    }

    // DEBUG: the readiness check main waits on (0x001D3B70): object type byte [0], state byte [1] (6 = done).
    PS2Runtime::RecompiledFunction g_dbgReady = nullptr;
    void dbgReadyHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t obj = getRegU32(ctx, 4), ra = getRegU32(ctx, 31);
        g_dbgReady(rdram, ctx, runtime);
        static uint32_t s_lastObj = 0, s_lastState = 0xFFFFFFFFu, s_count = 0;
        const uint32_t w0 = dbgWord(rdram, obj);
        if (obj != s_lastObj || w0 != s_lastState || (++s_count % 60u) == 0u)
        {
            s_lastObj = obj;
            s_lastState = w0;
            std::fprintf(stderr, "[raidou-dbg] ready?(0x%08X) ra=0x%08X w0=%08X w4=%08X [68]=%04X -> %u\n", obj, ra, w0,
                         dbgWord(rdram, obj + 4), dbgWord(rdram, obj + 0x68) & 0xFFFFu, getRegU32(ctx, 2));
        }
    }

    PS2Runtime::RecompiledFunction g_dbgReadReq = nullptr;
    PS2Runtime::RecompiledFunction g_dbgEvent = nullptr;
    void dbgReadReqHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        static int n = 0;
        if (n++ < 100)
            std::fprintf(stderr, "[raidou-dbg] readreq(h=0x%08X dst=0x%08X size=0x%X) ra=0x%08X\n", getRegU32(ctx, 4), getRegU32(ctx, 5),
                         getRegU32(ctx, 6), getRegU32(ctx, 31));
        g_dbgReadReq(rdram, ctx, runtime);
    }
    void dbgEventHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        static int n = 0;
        if (n++ < 200)
            std::fprintf(stderr, "[raidou-dbg] event(h=0x%08X ev=%u a2=0x%X a3=0x%X obj=0x%08X)\n", getRegU32(ctx, 4), getRegU32(ctx, 5),
                         getRegU32(ctx, 6), getRegU32(ctx, 7), getRegU32(ctx, 8));
        g_dbgEvent(rdram, ctx, runtime);
    }

    // Library functions the analyzer matched and bound to runtime handlers (config stubs) but that the recompiler did
    // not find as function starts, so the binding never reached the function table (NOTES 6). Bound here by address.
    struct AddressBinding
    {
        uint32_t address;
        const char *handler;
    };
    const AddressBinding kDroppedStubs[] = {
        {0x00377C90u, "sceGsPutDispEnv"},
        {0x00378D80u, "sceDmaReset"},
        {0x00379038u, "sceDmaGetEnv"},
        {0x00379168u, "sceDmaSendI"},
        {0x003791E0u, "sceDmaRecv"},
        {0x003792A8u, "sceDmaRecvI"},
        {0x00379360u, "sceDmaWatch"},
        {0x00379740u, "scePadEnd"},
        {0x003799A8u, "scePadPortClose"},
        {0x00379AC0u, "scePadGetFrameCount"},
        {0x00379C08u, "scePadStateIntToStr"},
        {0x00379E50u, "scePadInfoComb"},
        {0x00379F70u, "scePadInfoMode"},
        {0x0037A460u, "scePadInfoPressMode"},
        {0x0037A4C0u, "scePadEnterPressMode"},
        {0x0037A518u, "scePadExitPressMode"},
        {0x0037A570u, "scePadSetVrefParam"},
        {0x0037A640u, "scePadGetPortMax"},
        {0x0037A6A8u, "scePadGetSlotMax"},
        {0x0037A778u, "scePadSetWarningLevel"},
        {0x0037A870u, "sceCdCallback"},
        {0x0037AA30u, "sceCdInitEeCB"},
        {0x0037B2B0u, "sceCdNcmdDiskReady"},
        {0x0037BED0u, "sceCdStSeekF"},
        {0x0037BF00u, "sceCdStSeek"},
        {0x0037C0F0u, "sceCdStPause"},
        {0x0037C140u, "sceCdStResume"},
        {0x0037C198u, "sceCdStStat"},
        {0x0037D1F0u, "sceSdTransToIOP"},
        {0x0037D860u, "sceMcEnd"},
        {0x0037D8D0u, "sceMcChangeThreadPriority"},
        {0x0037D988u, "sceMcGetSlotMax"},
        {0x0037DB80u, "sceMcMkdir"},
        {0x0037DBB8u, "sceMcClose"},
        {0x0037DC70u, "sceMcSeek"},
        {0x0037DDD8u, "sceMcRead"},
        {0x0037DEF8u, "sceMcWrite"},
        {0x0037E418u, "sceMcGetDir"},
        {0x0037E5F8u, "sceMcChdir"},
        {0x0037E748u, "sceMcFormat"},
        {0x0037E810u, "sceMcDelete"},
        {0x0037E938u, "sceMcFlush"},
        {0x0037E9F0u, "sceMcSetFileInfo"},
        {0x0037EBC8u, "sceMcRename"},
        {0x0037ED30u, "sceMcUnformat"},
        {0x0037EDF8u, "sceMcGetEntSpace"},
        {0x00388A40u, "_printf_r"},
        {0x00394A68u, "iRotateThreadReadyQueue"},
        {0x003965A0u, "sceSifGetOtherData"},
        {0x00396D60u, "sceSifRemoveRpc"},
        {0x00396DF8u, "sceSifRemoveRpcQueue"},
        {0x00398560u, "sceIoctl"},
        {0x0039A888u, "sceSifAllocSysMemory"},
        {0x0039A9A0u, "sceSifLoadIopHeap"},
        {0x0039B848u, "sceSifLoadElf"},
        {0x0039B870u, "sceSifGetIopAddr"},
        {0x0039B960u, "sceSifSetIopAddr"},
        {0x0039BB80u, "sceSifIsAliveIop"},
        {0x0039C560u, "sceDeci2Close"},
        {0x0039C650u, "sceDeci2ExReqSend"},
        {0x0039C680u, "sceDeci2ExLock"},
        {0x0039C6A8u, "sceDeci2ExUnLock"},
        {0x0039C9D0u, "InitTLB"},
    };

    // sceSifRpcLoop (0x003970A8): the game's EE RPC server threads loop GetNextRequest / ExecRequest / SleepThread.
    // The runtime's stub returned at once; this serves IOP -> EE requests (SDFIOPFL reading sound files through the
    // game's file server) and sleeps when there are none, coming back here (a0 still holds the queue) afterwards.
    constexpr uint32_t kRpcLoopAddress = 0x003970A8u;
    void raidouRpcLoop(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t queue = getRegU32(ctx, 4);
        for (;;)
        {
            const uint32_t server = ps2_syscalls::iopEeRpcNextRequest(rdram, queue);
            ctx->pc = kRpcLoopAddress;
            if (server != 0u)
            {
                ps2_syscalls::iopEeRpcExec(rdram, ctx, runtime, server, kRpcLoopAddress); // does not return
                continue;
            }
            runtime->eeScheduler().sleepCurrent(); // returns only when a wake-up was already pending
        }
    }

    // DEBUG: pad reads (scePadRead 0x00379B10, a stub): count calls and log button changes.
    PS2Runtime::RecompiledFunction g_dbgPadRead = nullptr;
    void dbgPadReadHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t buffer = getRegU32(ctx, 6);
        g_dbgPadRead(rdram, ctx, runtime);
        static uint32_t s_calls = 0u, s_last = 0xFFFFFFFFu;
        ++s_calls;
        const uint32_t word = dbgWord(rdram, buffer);
        if (word != s_last || (s_calls % 600u) == 1u)
        {
            s_last = word;
            std::fprintf(stderr, "[raidou-pad] read #%u port=%u buf=0x%08X data=%08X %08X\n", s_calls, getRegU32(ctx, 4), buffer, word,
                         dbgWord(rdram, buffer + 4));
        }
    }

    void report(const char *what, bool ok)
    {
        std::fprintf(stderr, "[raidou] %s: %s\n", what, ok ? "bound" : "FAILED");
    }

    // ---- RAIDOU: 16:9 mode (PS2X_WIDESCREEN=1; NOTES.md "16:9 mode", include/runtime/gs/gs_widescreen.h) ----
    // The game builds every 3D projection in one routine, 0x003686B0 (a0 = camera struct; +0x04 aspect 1.165,
    // +0x18 W 512, +0x30 P, +0x70 screen scale = W / 2, +0x80 screen offset), called through `jal` (27 sites, no tail
    // `j`, so the function table hook sees all of them) for three static cameras. The offscreen camera 0x003AD640
    // (a 128x128 render to texture) is never touched.
    constexpr uint32_t kWsMainCamera = 0x003AD460u;
    constexpr uint32_t kWsOverlayCamera = 0x003AD810u; // full-screen 3D in the overlay layer
    // Constants that config/raidou_analyzer.toml [patches] make the game load from here instead of immediates
    // (lwc1 $fN, imm($zero): EE kernel RAM, used neither by the game nor by the runtime's kernel state; the runtime
    // pools start at 0x80000, the syscall mirror at 0x11F80). Written before the game runs, in both modes: with the
    // mode off they hold exactly the constants the unpatched instructions loaded.
    constexpr uint32_t kWsTableAngle = 0x00007FE4u;       // 0x2210A8 / 0x221218: screen-angle x delta factor, 1.0
    constexpr uint32_t kWsTableMarkerLeft = 0x00007FE8u;  // marker test (0x159C70): left screen bound, 0.0
    constexpr uint32_t kWsTableMarkerRight = 0x00007FECu; // ... right bound: 512.0
    constexpr uint32_t kWsTableLeft = 0x00007FF0u;  // background cell test (0x1570C0 / 0x1578A8): left screen bound, 0.0
    constexpr uint32_t kWsTableRight = 0x00007FF4u; // ... right bound: 512.0
    constexpr uint32_t kWsTableCone = 0x00007FF8u;  // particle spawn cone factor (0x242880, at 0x242AD4): 1.5
    constexpr uint32_t kWsTableScale = 0x00007FFCu; // 0x13D008's screen x scale (camera follow code): 512.0
    // 0x13CF00 / 0x13D120 (camera follow code) scale NDC by these .data vectors (256, 112, 1, 1), read nowhere else.
    constexpr uint32_t kWsNdcScaleA = 0x00447DC8u, kWsNdcScaleB = 0x00447DD8u;
    constexpr uint32_t kWsProjection = 0x003686B0u, kWsProjectionEnd = 0x003688D0u;
    float g_wsTableK = 1.0f; // the k the table holds now (EE thread): the sky strip hook below follows it

    void wsWriteFloat(uint8_t *rdram, uint32_t address, float value)
    {
        if (uint8_t *p = getMemPtr(rdram, address))
            std::memcpy(p, &value, sizeof(value));
    }

    // k = 1: the game's own constants. k < 1 (a frame drawn for 16:9):
    //  - background cells (both modes: the painting is drawn in the game's 512-wide screen space and squeezed by the
    //    GS): the 16:9 view there, 256 +- 256 / k (-85.33 .. 597.33);
    //  - markers (0x13CE28's screen x: reference space in mode b, the same bounds; frame space in mode a, 0 .. 512);
    //  - mode b: the screen-angle helpers' NDC x delta (P[0][0] * k) times 1 / k, the 4:3 angle (everything they
    //    orient is drawn in reference space and squeezed, then stretched back: it shows at the angle it is drawn at).
    //    Mode a keeps the game's angle (its 3D is drawn straight into the frame, whose x the presenter stretches);
    //  - mode b: the camera follow code's own screen scales / k, so it follows the player exactly as in 4:3 (its
    //    projections come out in the same reference space as the rest).
    void wsWriteTable(uint8_t *rdram, float k)
    {
        const float half = 256.0f / k;
        const bool modeB = !ps2xWidescreenModeA();
        g_wsTableK = k;
        wsWriteFloat(rdram, kWsTableAngle, modeB ? 1.0f / k : 1.0f);
        wsWriteFloat(rdram, kWsTableMarkerLeft, modeB ? 256.0f - half : 0.0f);
        wsWriteFloat(rdram, kWsTableMarkerRight, modeB ? 256.0f + half : 512.0f);
        wsWriteFloat(rdram, kWsTableLeft, 256.0f - half);
        wsWriteFloat(rdram, kWsTableRight, 256.0f + half);
        wsWriteFloat(rdram, kWsTableCone, 1.5f / k);
        wsWriteFloat(rdram, kWsTableScale, modeB ? 512.0f / k : 512.0f);
        if (ps2xWidescreen() && modeB)
        {
            wsWriteFloat(rdram, kWsNdcScaleA, half);
            wsWriteFloat(rdram, kWsNdcScaleB, half);
        }
    }

    // The sky strip of 0x13B0F8 (0x13B234..0x13B3DC): two textured quads drawn by 0x109C38 (x f12, y f13, w f14,
    // h f15, u f16, v f17, du f18, dv f19), 256 * zoom pixels each, side by side over the 4:3 view (x zoom * 0 and
    // zoom * 256 plus the zoom offset), U wrapping at 512. The GS squeezes them with the scene's 2D, so in 16:9 they
    // would cover only the 4:3 centre: each quad is made 1 / k as wide, the left one growing leftwards (its U start
    // moving back by the same span, wrapped into 0 .. 512 like the game's own), the right one rightwards. Followed
    // with the table (g_wsTableK), like the background cells drawn with it.
    constexpr uint32_t kWsQuad = 0x00109C38u;
    constexpr uint32_t kWsSkyLeftReturn = 0x0013B390u;  // $ra of the jal at 0x13B388
    constexpr uint32_t kWsSkyRightReturn = 0x0013B3DCu; // $ra of the jal at 0x13B3D4
    PS2Runtime::RecompiledFunction g_wsQuad = nullptr;
    void wsQuadHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t ra = getRegU32(ctx, 31);
        if ((ra == kWsSkyLeftReturn || ra == kWsSkyRightReturn) && g_wsTableK < 1.0f)
        {
            const float grow = 1.0f / g_wsTableK - 1.0f; // 1/3 at 16:9
            if (ra == kWsSkyLeftReturn)
            {
                ctx->f[12] -= ctx->f[14] * grow;
                float u = ctx->f[16] - ctx->f[18] * grow;
                if (u < 0.0f)
                    u += 512.0f;
                ctx->f[16] = u;
            }
            ctx->f[14] *= 1.0f + grow;
            ctx->f[18] *= 1.0f + grow;
        }
        g_wsQuad(rdram, ctx, runtime);
    }

    // The routine returned to its caller (it did not stop at one of its calls out, tanf 0x381C90 / matrix multiply
    // 0x364CD0, or a checkpoint inside, to be resumed later through the function table at 0x3687C0 / 0x3687FC).
    bool wsProjectionDone(const R5900Context *ctx)
    {
        const uint32_t pc = ctx->pc;
        return pc != 0u && pc != 0x00381C90u && pc != 0x00364CD0u && !(pc >= kWsProjection && pc < kWsProjectionEnd);
    }

    // Mode a only: +0x80 = centre +0x10 plus the zoom pan (gp-0x2474, added after the routine's calls out). The 3D is
    // drawn straight into the frame there, so the pan is scaled by k about the centre to stay on the squeezed
    // background (mode b keeps everything, pan included, in reference space: nothing to do).
    void wsScalePan(uint8_t *rdram, uint32_t camera, float k)
    {
        uint8_t *centre = getMemPtr(rdram, camera + 0x10u), *offset = getMemPtr(rdram, camera + 0x80u);
        if (!centre || !offset)
            return;
        float c = 0.0f, o = 0.0f;
        std::memcpy(&c, centre, sizeof(c));
        std::memcpy(&o, offset, sizeof(o));
        o = c + k * (o - c);
        std::memcpy(offset, &o, sizeof(o));
    }

    PS2Runtime::RecompiledFunction g_wsProjection = nullptr; // the generated 0x003686B0 (also its resume entries)
    void wsProjectionHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t camera = getRegU32(ctx, 4);
        const bool main = camera == kWsMainCamera;
        // Widened only while the EE draws for 16:9 (the GS squeezes and the presenter shows 16:9 then).
        const bool widen = (main || camera == kWsOverlayCamera) && ps2xWsEeWide();
        const float k = widen ? ps2xWideSqueeze() : 1.0f;
        if (main)
        {
            ps2xWsNoteMainProjection(); // this frame shows the 3D world (the EE's per-vblank 16:9 decision)
            wsWriteTable(rdram, k);
        }
        uint8_t *field = widen ? getMemPtr(rdram, camera + (ps2xWidescreenModeA() ? 0x04u : 0x18u)) : nullptr;
        if (!field)
        {
            g_wsProjection(rdram, ctx, runtime);
            return;
        }
        // Mode b: W / k gives P[0][0] * k (the wider frustum: every EE / VU0 / VU1 clip and cull test derives from P)
        // and the screen x scale +0x70 = W / 2 / k (reference space). Mode a: aspect / k gives P[0][0] * k only. The
        // routine reads both fields before its first call out (0x3686D8 / 0x368710; tanf at 0x3687B8), so putting them
        // back as soon as it returns is right even when it stopped at that call for a checkpoint.
        float saved = 0.0f;
        std::memcpy(&saved, field, sizeof(saved));
        const float scaled = saved / k;
        std::memcpy(field, &scaled, sizeof(scaled));
        g_wsProjection(rdram, ctx, runtime);
        std::memcpy(field, &saved, sizeof(saved));
        if (ps2xWidescreenModeA() && wsProjectionDone(ctx))
            wsScalePan(rdram, camera, k);
    }

    // Mode a: the rest of 0x003686B0 resumed after a checkpoint at one of its calls out (s0 = the camera).
    void wsProjectionResumeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t camera = getRegU32(ctx, 16);
        g_wsProjection(rdram, ctx, runtime);
        if ((camera == kWsMainCamera || camera == kWsOverlayCamera) && ps2xWsEeWide() && wsProjectionDone(ctx))
            wsScalePan(rdram, camera, ps2xWideSqueeze());
    }

    // Address bindings go through this trampoline. ps2_game_overrides::bindAddressHandler puts the raw runtime
    // handler in the function table, which only works for `jal` calls (the generated caller carries on by itself). A
    // tail `j` returns to the scheduler, which then needs ctx->pc = $ra like a generated stub sets it; without that the
    // scheduler re-ran the handler forever (sceGsPutDispEnv, reached by `j` from 0x00357AA8). The entry pc picks the
    // handler.
    std::unordered_map<uint32_t, PS2Runtime::RecompiledFunction> g_boundHandlers;
    void stubTrampoline(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const auto handler = g_boundHandlers.find(ctx->pc);
        ctx->pc = getRegU32(ctx, 31);
        if (handler != g_boundHandlers.end())
            handler->second(rdram, ctx, runtime);
    }
    bool bindStub(PS2Runtime &runtime, uint32_t address, const char *handlerName)
    {
        if (!ps2_game_overrides::bindAddressHandler(runtime, address, handlerName))
            return false;
        PS2Runtime::RecompiledFunction handler = runtime.lookupFunction(address);
        if (!handler)
            return false;
        g_boundHandlers[address] = handler;
        return runtime.replaceFunction(address, &stubTrampoline);
    }

    void applyRaidou(PS2Runtime &runtime)
    {
        // sceCdLayerSearchFile (CD library, 0x0037AE08): binds to the IOP's CD search-file RPC server 0x80000597 in
        // a delay loop until it answers. Nothing serves it here, so boot stopped there for good (NOTES 3). The
        // runtime's sceCdSearchFile looks the file up in the game folder; the arguments line up (fp, name), and the
        // third (layer) does not matter on this single-layer disc.
        report("sceCdLayerSearchFile@0x0037AE08 -> sceCdSearchFile",
               bindStub(runtime, 0x0037AE08u, "sceCdSearchFile"));

        // SIF software registers (NOTES 4). The game's sifcmd keeps its own table at 0x0050B200, written only by its
        // SET_SREG system handler; that handler belongs to the game's sceSifInitCmd, which is bound to the runtime and
        // never installs it. Reading and writing through the runtime instead puts the IOP's SET_SREG replies (sent by
        // MSIFRPC during the sceSifMInitRpc handshake) where the game looks.
        report("sceSifGetSreg@0x00395A70", bindStub(runtime, 0x00395A70u, "sceSifGetSreg"));
        report("sceSifSetSreg@0x00395A88", bindStub(runtime, 0x00395A88u, "sceSifSetSreg"));
        report("_sceSifSendCmd@0x00395DF8 (mode argument)", runtime.replaceFunction(0x00395DF8u, &raidouSifSendCmdMode));

        int bound = 0;
        for (const AddressBinding &binding : kDroppedStubs)
        {
            if (bindStub(runtime, binding.address, binding.handler))
                ++bound;
            else
                std::fprintf(stderr, "[raidou] no runtime handler for %s@0x%08X\n", binding.handler, binding.address);
        }
        std::fprintf(stderr, "[raidou] bound %d/%zu dropped library stubs\n", bound, sizeof(kDroppedStubs) / sizeof(kDroppedStubs[0]));
        g_dbgFileRead = runtime.lookupFunction(0x0036C330u);
        report("file-load trace", g_dbgFileRead && runtime.replaceFunction(0x0036C330u, &dbgFileReadHook));
        if (const char *heapCheck = std::getenv("PS2X_HEAP_CHECK"); heapCheck && heapCheck[0] == '1')
        {
            g_heapAlloc = runtime.lookupFunction(0x00356948u);
            g_heapFree = runtime.lookupFunction(0x00356A28u);
            g_heapInit = runtime.lookupFunction(0x00356B88u);
            report("heap check init hook (0x00356B88)", g_heapInit && runtime.replaceFunction(0x00356B88u, &heapInitHook));
            g_heapTracking = true; // alloc / free report from inside the generated functions (raidouHeap* below)
            report("heap check (alloc 0x00356948 / free 0x00356A28)", g_heapAlloc && g_heapFree);
        }
        report("sceSifRpcLoop@0x003970A8 (IOP -> EE RPC server loop)", runtime.replaceFunction(kRpcLoopAddress, &raidouRpcLoop));
        g_dbgPadRead = runtime.lookupFunction(0x00379B10u);
        report("DEBUG pad read hook", g_dbgPadRead && runtime.replaceFunction(0x00379B10u, &dbgPadReadHook));

        // RAIDOU: 16:9 mode. The constants table is written in both modes (the patched instructions read it; off, it
        // holds the game's own values); the projection hook exists only with PS2X_WIDESCREEN=1.
        wsWriteTable(runtime.memory().getRDRAM(), 1.0f);
        if (ps2xWidescreen())
        {
            g_wsProjection = runtime.lookupFunction(kWsProjection);
            report(ps2xWidescreenModeA() ? "16:9 mode (PS2X_WIDESCREEN=1, mode a): projection 0x003686B0"
                                         : "16:9 mode (PS2X_WIDESCREEN=1): projection 0x003686B0",
                   g_wsProjection && runtime.replaceFunction(kWsProjection, &wsProjectionHook));
            if (ps2xWidescreenModeA())
                report("16:9 mode a: projection resume entries 0x003687C0 / 0x003687FC",
                       g_wsProjection && runtime.replaceFunction(0x003687C0u, &wsProjectionResumeHook) &&
                           runtime.replaceFunction(0x003687FCu, &wsProjectionResumeHook));
            g_wsQuad = runtime.lookupFunction(kWsQuad);
            report("16:9 mode: sky strip quads (0x00109C38 from 0x0013B388 / 0x0013B3D4)",
                   g_wsQuad && runtime.replaceFunction(kWsQuad, &wsQuadHook));
        }
    }
}

PS2_REGISTER_GAME_OVERRIDE("Raidou (SLUS-214.31 v1.00)", "SLUS_214.31", 0x00100008u, 0x58ECD41Eu, applyRaidou)


// DEBUG (PS2X_HEAP_CHECK=1): called from inside the generated alloc 0x00356948 (entry, return) and free 0x00356A28
// (entry) after a local debug edit of recompiled/ (scratchpad patch_gen_heap.py), because `j func` tail calls are
// emitted as direct C++ calls and never pass through the function table.
void raidouHeapAllocEntry(R5900Context *ctx, PS2Runtime *runtime)
{
    if (!g_heapTracking)
        return;
    g_heapPendingAlloc[runtime->eeScheduler().currentThreadId()] = {getRegU32(ctx, 4), getRegU32(ctx, 31)};
}

void raidouHeapAllocExit(R5900Context *ctx, PS2Runtime *runtime)
{
    if (!g_heapTracking)
        return;
    auto it = g_heapPendingAlloc.find(runtime->eeScheduler().currentThreadId());
    const uint32_t size = it != g_heapPendingAlloc.end() ? it->second.first : 0u;
    const uint32_t ra = it != g_heapPendingAlloc.end() ? it->second.second : ctx->pc;
    const uint32_t block = getRegU32(ctx, 2) & 0x01FFFFFFu;
    ++g_heapAllocs;
    heapStats(runtime);
    if (block == 0u)
        return;
    HeapBlock &b = g_heapBlocks[block];
    if (b.live)
        heapReport("ALLOC OF LIVE BLOCK", block, b, ra, size, runtime);
    b.live = true;
    b.size = size;
    heapPush(b, 'A', ra, size, runtime);
}

void raidouHeapFreeEntry(R5900Context *ctx, PS2Runtime *runtime)
{
    if (!g_heapTracking)
        return;
    const uint32_t block = getRegU32(ctx, 4) & 0x01FFFFFFu, ra = getRegU32(ctx, 31);
    ++g_heapFrees;
    heapStats(runtime);
    if (block == 0u)
        return;
    HeapBlock &b = g_heapBlocks[block];
    std::array<uint32_t, 48> stack{};
    {
        uint8_t *rdram = runtime->memory().getRDRAM();
        const uint32_t sp = getRegU32(ctx, 29) & 0x01FFFFFFu;
        uint32_t n = 0;
        for (uint32_t off = 0; off < 0x200u && n < stack.size() && sp + off + 4u <= 0x02000000u; off += 4u)
        {
            uint32_t w = 0;
            std::memcpy(&w, rdram + sp + off, 4u);
            if (w >= 0x00100000u && w < 0x003A0000u && (w & 3u) == 0u)
                stack[n++] = w;
        }
    }
    if (!b.live)
    {
        heapReport(b.count ? "FREE OF FREED BLOCK" : "FREE OF UNKNOWN BLOCK", block, b, ra, b.size, runtime);
        if (g_heapReports[1] <= 30u)
        {
            std::string prev, now;
            char buf[16];
            for (uint32_t w : b.freeStack)
                if (w) { std::snprintf(buf, sizeof(buf), " %06X", w); prev += buf; }
            for (uint32_t w : stack)
                if (w) { std::snprintf(buf, sizeof(buf), " %06X", w); now += buf; }
            std::fprintf(stderr, "[heap]    earlier free stack:%s" "\n", prev.c_str());
            std::fprintf(stderr, "[heap]    this free stack:%s" "\n", now.c_str());
        }
    }
    b.freeStack = stack;
    b.live = false;
    heapPush(b, 'F', ra, b.size, runtime);
}


// DEBUG (PS2X_JOB_LOG=1): loader-job state at the load callback 0x1D3E38 (a0 = request, a1 = event, t0 = job) and at
// the main thread's job release 0x1D36F0 / 0x1D3768 (a0 = job). Called from a local debug edit of recompiled/.
void raidouJobLog(const char *where, R5900Context *ctx, PS2Runtime *runtime)
{
    static const bool s_on = []
    {
        const char *v = std::getenv("PS2X_JOB_LOG");
        return v && v[0] == '1';
    }();
    if (!s_on)
        return;
    uint8_t *rdram = runtime->memory().getRDRAM();
    const bool callback = where[0] == 'c';
    const uint32_t job = (callback ? getRegU32(ctx, 8) : (std::strncmp(where, "rel36", 5) == 0 ? 0u : getRegU32(ctx, 4))) & 0x01FFFFFFu;
    const bool releaseFn = std::strncmp(where, "rel36", 5) == 0;
    const uint32_t req = (callback || releaseFn) ? (getRegU32(ctx, 4) & 0x01FFFFFFu) : 0u;
    uint32_t w0 = 0, wC = 0, reqState = 0;
    if (job >= 0x100000u && job + 0x10u < 0x02000000u)
    {
        std::memcpy(&w0, rdram + job, 4u);
        std::memcpy(&wC, rdram + job + 0xCu, 4u);
    }
    if (req >= 0x100000u && req + 0x18u < 0x02000000u)
        reqState = rdram[req + 0x16u];
    std::fprintf(stderr, "[job] %-13s thread=%d tick=%llu job=0x%08X b0=%u state=%u +C=0x%08X event=%d req=0x%08X reqstate=%u ra=0x%08X" "\n",
                 where, runtime->eeScheduler().currentThreadId(),
                 static_cast<unsigned long long>(runtime->eeScheduler().currentVSyncTick()), job, w0 & 0xFFu, (w0 >> 8) & 0xFFu,
                 wC, callback ? static_cast<int>(getRegU32(ctx, 5)) : -1, req, reqState, getRegU32(ctx, 31));
    if (g_ps2WriteShadowPc && job >= 0x100000u && job + 0x10u < 0x02000000u)
        std::fprintf(stderr, "[job]    shadow +0 by %08X tick %u, +C by %08X tick %u\n", g_ps2WriteShadowPc[job >> 2],
                     g_ps2WriteShadowTick[job >> 2], g_ps2WriteShadowPc[(job + 0xCu) >> 2], g_ps2WriteShadowTick[(job + 0xCu) >> 2]);
}
