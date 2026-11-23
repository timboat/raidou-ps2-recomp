// Raidou (SLUS-214.31, v1.00) game overrides for PS2Recomp's runtime. Our own code (GPL-3.0); no game code here.
//
// Linked into ps2xRuntime/src/runner (the file name starts with "zz_" so the runner's unity build adds it to its
// last batch and an edit here rebuilds only that batch). Matched by ELF name, entry point and CRC32, so it never
// applies to another game or build. NOTES.md says why each binding exists.

#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_syscalls.h"

#include <cstdio>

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

    void report(const char *what, bool ok)
    {
        std::fprintf(stderr, "[raidou] %s: %s\n", what, ok ? "bound" : "FAILED");
    }

    void applyRaidou(PS2Runtime &runtime)
    {
        // sceCdLayerSearchFile (CD library, 0x0037AE08): binds to the IOP's CD search-file RPC server 0x80000597 in
        // a delay loop until it answers. Nothing serves it here, so boot stopped there for good (NOTES 3). The
        // runtime's sceCdSearchFile looks the file up in the game folder; the arguments line up (fp, name), and the
        // third (layer) does not matter on this single-layer disc.
        report("sceCdLayerSearchFile@0x0037AE08 -> sceCdSearchFile",
               ps2_game_overrides::bindAddressHandler(runtime, 0x0037AE08u, "sceCdSearchFile"));

        // SIF software registers (NOTES 4). The game's sifcmd keeps its own table at 0x0050B200, written only by its
        // SET_SREG system handler; that handler belongs to the game's sceSifInitCmd, which is bound to the runtime and
        // never installs it. Reading and writing through the runtime instead puts the IOP's SET_SREG replies (sent by
        // MSIFRPC during the sceSifMInitRpc handshake) where the game looks.
        report("sceSifGetSreg@0x00395A70", ps2_game_overrides::bindAddressHandler(runtime, 0x00395A70u, "sceSifGetSreg"));
        report("sceSifSetSreg@0x00395A88", ps2_game_overrides::bindAddressHandler(runtime, 0x00395A88u, "sceSifSetSreg"));
        report("_sceSifSendCmd@0x00395DF8 (mode argument)", runtime.replaceFunction(0x00395DF8u, &raidouSifSendCmdMode));

    }
}

PS2_REGISTER_GAME_OVERRIDE("Raidou (SLUS-214.31 v1.00)", "SLUS_214.31", 0x00100008u, 0x58ECD41Eu, applyRaidou)
