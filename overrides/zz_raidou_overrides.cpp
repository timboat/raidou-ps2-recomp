// Raidou (SLUS-214.31, v1.00) game overrides for PS2Recomp's runtime. Our own code (GPL-3.0); no game code here.
//
// Linked into ps2xRuntime/src/runner (the file name starts with "zz_" so the runner's unity build adds it to its
// last batch and an edit here rebuilds only that batch). Matched by ELF name, entry point and CRC32, so it never
// applies to another game or build. NOTES.md says why each binding exists.

#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_syscalls.h"
#include "runtime/ee_scheduler.h"

namespace ps2_syscalls // runtime/src/lib/Kernel/Syscalls/RPC.h (not on the runner's include path)
{
    uint32_t iopEeRpcNextRequest(uint8_t *rdram, uint32_t queueAddress);
    void iopEeRpcExec(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t serverAddress, uint32_t resumePc);
}

#include <cstdio>
#include <string>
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
        report("sceSifRpcLoop@0x003970A8 (IOP -> EE RPC server loop)", runtime.replaceFunction(kRpcLoopAddress, &raidouRpcLoop));
        g_dbgPadRead = runtime.lookupFunction(0x00379B10u);
        report("DEBUG pad read hook", g_dbgPadRead && runtime.replaceFunction(0x00379B10u, &dbgPadReadHook));
    }
}

PS2_REGISTER_GAME_OVERRIDE("Raidou (SLUS-214.31 v1.00)", "SLUS_214.31", 0x00100008u, 0x58ECD41Eu, applyRaidou)
