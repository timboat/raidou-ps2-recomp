// Raidou (SLUS-214.31, v1.00) game overrides for PS2Recomp's runtime. Our own code (GPL-3.0); no game code here.
//
// Linked into ps2xRuntime/src/runner (the file name starts with "zz_" so the runner's unity build adds it to its
// last batch and an edit here rebuilds only that batch). Matched by ELF name, entry point and CRC32, so it never
// applies to another game or build. NOTES.md says why each binding exists.

#include "game_overrides.h"
#include "ps2_runtime.h"

#include <cstdio>

namespace
{
    void applyRaidou(PS2Runtime &runtime)
    {
        // sceCdLayerSearchFile (CD library, 0x0037AE08): binds to the IOP's CD search-file RPC server 0x80000597 in
        // a delay loop until it answers. Nothing serves it here, so boot stopped there for good (NOTES 3). The
        // runtime's sceCdSearchFile looks the file up in the game folder; the arguments line up (fp, name), and the
        // third (layer) does not matter on this single-layer disc.
        const bool ok = ps2_game_overrides::bindAddressHandler(runtime, 0x0037AE08u, "sceCdSearchFile");
        std::fprintf(stderr, "[raidou] sceCdLayerSearchFile@0x0037AE08 -> sceCdSearchFile: %s\n", ok ? "bound" : "FAILED");
    }
}

PS2_REGISTER_GAME_OVERRIDE("Raidou (SLUS-214.31 v1.00)", "SLUS_214.31", 0x00100008u, 0x58ECD41Eu, applyRaidou)
