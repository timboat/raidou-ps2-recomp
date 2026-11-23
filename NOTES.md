# Raidou PS2 recomp: development notes

Shin Megami Tensei: Devil Summoner - Raidou Kuzunoha vs. the Soulless Army (USA, **SLUS-21431**, disc v1.00, NTSC),
statically recompiled with [PS2Recomp](https://github.com/ran-j/PS2Recomp) (GPL-3.0). Built from the user's own disc
image only; nothing from the game is in this repo.

Power safety on this PC (RTX 4090 + 7950X3D, a failing power supply): builds and the recompiler run with at most 12
jobs / workers, one game copy at a time with vsync or a frame cap, no stress tests.

## 1. Setup (2026-11-23)

- **Disc:** `../Shin Megami Tensei - Devil Summoner - Raidou Kuzunoha vs. the Soulless Army (USA).iso` (3,186,098,176
  bytes). `SYSTEM.CNF`: `BOOT2 = cdrom0:\SLUS_214.31;1`, `VER = 1.00`, `VMODE = NTSC`.
- **Extracted** with `tools/extract_iso.py` (our own ISO9660 reader) into `game/` (git-ignored): 47 files, 3,018 MB.
  - `SLUS_214.31`: the main ELF, 3,624,592 bytes, MIPS-III (R5900), statically linked, stripped.
  - `IRX/`, `SOUNDIRX/`, `USERIRX/`: IOP modules.
  - `DDS3.IMG` + `DDS3.DDT`: the game's data archive and its table.
  - `SMOVIE/`, `SMOVIE2/`: movies.
  - `ZZZ100MB.DAT`, `ZZZ200MB.DAT`: padding.
- **Tooling:** PS2Recomp cloned into `deps/PS2Recomp` (git-ignored), upstream `e563698` (2026-10-23). Tools built
  with Visual Studio 18 2026 (Release, `-j 12`): `build/tools/.../ps2_recomp.exe`, `ps2_analyzer.exe`.
  - Ghidra 12.1.3 (with JDK 21) is on this PC, but stock Ghidra has no R5900 / Emotion Engine processor. The preferred
    Ghidra function-map export (`ps2xRecomp/tools/ghidra/ExportPS2Functions.java`) needs an EE language add-on, so
    the first pass uses PS2Recomp's own analyzer (its documented fallback).

## 2. First recompile (2026-11-23)

- `ps2_analyzer game/SLUS_214.31 config/raidou_analyzer.toml`:
  - 213 Sony library functions matched to runtime handlers (bound by address, e.g. `sceGsResetGraph@0x00377660`);
  - 218 library-like functions without a runtime handler (informational);
  - 263 jump tables; 0 instruction patches.
- Config edits: `output = "recompiled/"`, `output_worker_threads = 12`.
- `ps2_recomp config/raidou_analyzer.toml`:
  - 10,428 functions found; 10,278 recompiled, 150 stubs, 0 skipped, **0 decode failures, 0 errors**;
  - 992 warnings, nearly all "unresolved JR/JALR" (computed jumps: switch tables and function pointers). Their
    targets get "fallback entries", and at run time an unresolved jump goes through `runtime->lookupFunction`;
  - output: 10,441 C++ files (185 MB) + `ps2_recompiled_functions.h`, `ps2_recompiled_stubs.h`,
    `register_functions.cpp` in `recompiled/` (git-ignored).
- Runtime build: the generated files are hard-linked into `deps/PS2Recomp/ps2xRuntime/src/runner` (.cpp) and
  `include` (.h), PS2Recomp's documented way, then `ps2xRuntime` is built as `ps2EntryRunner`.
  `PS2X_ENABLE_FFMPEG=OFF`: the upstream default downloads a third-party prebuilt FFmpeg; without it, MPEG movies
  show stub frames.

- Runtime built (Release, `-j 12`): `build/runtime/ps2xRuntime/Release/ps2EntryRunner.exe`, 71 MB, 0 errors.
  Run: `ps2EntryRunner.exe <repo>\game\SLUS_214.31` (working folder `run/`). The window is a 640x448 raylib
  window, capped at 60 fps (`SetTargetFPS(60)`), drawn by the runtime's software (CPU) GS.

## 3. First boot runs (2026-11-23)

- **Run 1:** the ELF loads (code 0x100000-0x3AD1D8, data to 0x50F970), entry 0x100008. SIF init. IRX 1
  `SIO2MAN.IRX` and 2 `PADMAN.IRX` load in ps2xIOP. Then **90 s at pc 0x37AEC0**: `sceCdLayerSearchFile`
  (0x0037AE08, CD library) binds to the IOP CD search-file RPC server 0x80000597 in a delay loop until it answers,
  and nothing serves it.
- **Fix:** a game override, `overrides/zz_raidou_overrides.cpp` (copied into `ps2xRuntime/src/runner`; matched by
  ELF name SLUS_214.31, entry 0x00100008 and CRC32 0x58ECD41E). It binds 0x0037AE08 to the runtime's
  `sceCdSearchFile`, which looks files up in the game folder (same fp/name arguments; the layer argument does not
  matter on a single-layer disc). Rebuilding only that unity batch takes 25 s.
- **Run 2:**
  - `sceCdSearchFile` finds `\DDS3.IMG` (LSN 0x100000, 0x47C89000 bytes);
  - IRX 3-6 load and start: `MCMAN`, `MCSERV`, `MSIFRPC` (prints "Multi-thread available sifrpc module..."), and the
    game's own `USERIRX\SDFIOP.IRX` (sound);
  - the first `sceDmaSend` (ch 0x10008000, VIF1);
  - 7 EE threads.
- **Now stuck at pc 0x37C3E8:** `sceSifMInitRpc` (0x0037C348, the multi-thread RPC client). It adds a SIF command
  handler (func_395DA0), sends SIF command 0x80000001 with 0x18 bytes (func_395F30, logged as
  `[sceSifSendCmd] cid=0x80000001 ... psize=0x18`), then loops `while (func_395A70(1) == 0)`; func_395A70 is likely
  `sceSifGetSreg(1)`. The IOP's MSIFRPC is supposed to set SIF software register 1 in reply. That write does not
  reach the EE side.

## What's missing to boot (next steps)

1. **The MSIFRPC handshake:** make the IOP's reply to command 0x80000001 set EE-visible SIF software register 1.
   Check how ps2xIOP routes SIF commands and SREG writes (upstream added syscalls 0x79 / 0x7A for SIF registers in
   2c5fbb9). Confirm what func_395A70 is (sceSifGetSreg) and func_395F30 (sceSifSendCmd). Then the game's
   multi-thread RPC calls to MSIFRPC servers must work, since its file and sound streaming likely goes through
   them.
2. **The data archive:** `DDS3.IMG` is opened through sceCdSearchFile and read with `sceCdRead` (runtime handler
   bound by the analyzer). Check that the reads return the right sectors once boot gets there.
3. **Sound:** `SDFIOP.IRX` is the game's own sound driver on the IOP. Expect gaps in the SPU2 emulation.
4. **Graphics:** VIF1 DMA has started. The software GS and the VU1 interpreter will be slow ("performance is very
   bad for VU and GS" upstream). A GPU GS renderer is the long-term fix, like Demon's Souls' D3D12 work.
5. **Better function boundaries:** an Emotion Engine language add-on for Ghidra 12.1.3, then
   `ExportPS2Functions.java`, would replace the analyzer's heuristics (992 unresolved computed jumps today).
6. **Movies:** FFmpeg is off (stub frames). Building FFmpeg ourselves, or a vetted prebuilt, would turn it on.
