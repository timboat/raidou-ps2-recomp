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

## 4. The MSIFRPC handshake and multi-thread RPC (2026-11-23)

All PS2Recomp changes are in `patches/0001-raidou-runtime-fixes.patch`, one diff against upstream `e563698`
(sections 4 and 5). Apply it with `git -C deps/PS2Recomp apply ../../patches/0001-raidou-runtime-fixes.patch`.

- **How the handshake works:** it is symmetric. The game's `sceSifMInitRpc` (0x0037C348) and MSIFRPC's IOP copy
  (export 4, called by SDFIOP) each send SIF system command SET_SREG (0x80000001) {reg 1, value 1} to the other side,
  then poll their own sreg 1. MSIFRPC adds IOP command handlers 0x80000019 (bind), 0x8000001A (call) and 0x8000001D;
  the game adds 0x80000018 (`_request_end`, 0x0037C4E8). Requests go to a server thread through a message box, and
  each bind starts a worker thread (entry 0xB28 in MSIFRPC).
- **What was broken:**
  1. EE->IOP commands went nowhere: both runtime `sceSifSendCmd`s only logged. One also copied the extra data into EE
     RAM, not IOP RAM.
  2. The runtime read arguments 5 and 6 (`dest_extra`, `size_extra`) from the stack; the EE ABI passes them in t0/t1.
  3. On the IOP, sifcmd GetSreg / SetSreg / AddCmdHandler / RemoveCmdHandler (imports 6, 7, 10, 11) were no-ops.
  4. IOP->EE SET_SREG had no handler. The game reads its sregs from its own table at 0x0050B200, which only its own
     SET_SREG system handler writes, and that handler is never installed (its `sceSifInitCmd` is bound to the runtime).
  5. The analyzer bound the game's `_sceSifSendCmd` (0x00395DF8, which takes an extra mode argument) straight to
     `sceSifSendCmd`.
  6. ps2xIOP had no `thmsgbx` (message boxes): MSIFRPC's server thread printed "CreateMbx() failed." and spun on
     `ReceiveMbx`.
  7. `SetupThread(stack = -1)` started the main thread's `$sp` at `RAM end - stack_size` (the bottom of its stack),
     and the runtime also carves SIF-handler and interrupt stacks down from the end of RAM. The second `_request_end`
     invocation got sp 0x01FFBFF0, just above the waiting main thread's sp 0x01FFBFD0. Its frame overwrote the saved
     `$ra` of the bind wrapper (0x0037C5F0) with 0x20507240, its packet pool address, and the thread then jumped
     there.
- **Fixes:**
  - Runtime (patch): one `sceSifSendCmd` copies the extra data to IOP RAM, fills the 16-byte header, and delivers the
    packet through the new `PS2Runtime::sendIopSifCommand` -> `IopSubsystem::receiveSifCommand`. IOP->EE SET_SREG
    sets the runtime's sreg table.
  - `SetupThread(-1, size)`: `$sp` = end of RAM, and the top `size` bytes are reserved from the callback-stack
    allocator first.
  - ps2xIOP (patch): sifcmd keeps 32 sregs, records `sceSifAddCmdHandler` handlers and runs them for EE commands
    (system SET_SREG is handled directly). New `thmsgbx` imports 4-11 (Create/Delete/Send/iSend/Receive/Poll/Refer):
    a FIFO of message pointers; receivers wait and are handed the message on send. Note `ReceiveMbx(void **msg,
    int id)` takes the id second.
  - Game override: 0x00395A70 / 0x00395A88 bound to the runtime's `sceSifGetSreg` / `sceSifSetSreg`; 0x00395DF8
    replaced by a shim that drops the mode argument and calls `sceSifSendCmd`.
- **Run 7 (90 s):**
  - Handshake done; MRPC bind (0x80000019) and the first `sceSifMCallRpc` (0x8000001A, 0x2A bytes of extra data)
    reach SDFIOP, which runs `sdfLoadStartModule`.
  - That load fails ("isn't module file") on unhandled IOP `ioman` imports 4 (open), 8 (read) and 5 (close). It is
    loading the `SOUNDIRX` modules.
  - The game starts CD streaming (`sceCdStStart` / `sceCdStRead` at LSN 0x11F41B, `MPEG:CdStreamStart`); 9 EE threads.
  - Then: an indirect call to a garbage address 0x39E2D41B from 0x0035BF64 (a0 0x9240CE15). The main thread idles at
    0x36D4F0.

## 5. From the handshake to a running frame loop (2026-11-23)

Each item below was a hard stop; they are in boot order. `tools/test_run.ps1 -Name N -Seconds S [-Shots "a,b"]`
runs one copy (minimised, or visible with PNG screenshots) and stops it by its own PID.

1. **IOP `ioman` and `modload`:** ps2xIOP had only AddDrv/DelDrv. Added open/close/read/write/lseek on host files
   (through the runtime's guest-path mapping), `LoadModuleBuffer` (modload 10, from IOP RAM, not started) and
   `StartModule` (modload 8). SDFIOP now loads SDRDRV ("SDR driver version 4.0.1"), MODHSYN/MODMIDI/MODMSIN,
   SDFIOPFL and SDFSDMAN. The IOP `printf` now formats its arguments.
2. **Heap too small (the garbage JALR at 0x0035BF64):** the game asks `malloc` for a 24 MB heap (0x1800000) that it
   carves itself. The runtime capped the guest heap at 0x01F00000 and kept the top 1 MB for its own pools and
   callback stacks, so malloc returned NULL; the game's allocator then handed out addresses counted from 0 and loaded
   `/font/*.fnt` over its own `.data` (the frame-task table at 0x0043EA08). Fix: the runtime's pools (RPC
   packets/servers, TLS, boot mode) and callback stacks moved to 0x00080000-0x00100000 (the kernel's half of low RAM,
   unused by games); the heap may now run up to the main stack's bottom (`setGuestHeapCeiling`, set by SetupThread).
3. **Code pointers the analyzer missed:** indirect calls to 0x00222AD0 and 0x00237498 failed (leaf functions folded
   into their neighbours). `tools/find_entry_points.py` + a wider scan add every code address that appears as a data
   word or lui/addiu pair as an `entry_points` hint (3,483 entries, `codeptr_*` / `fnptr_*` in the config); they
   become resumable entries. `tools/sync_recompiled.py` re-links `recompiled/` into the runner after a recompile
   (then re-run cmake's configure step, with `-DPS2X_ENABLE_AGRESSIVE_LOGS=OFF`: see Speed below).
4. **Lost wake-ups (the render thread slept forever):** an interrupt handler runs as an invocation on the thread it
   interrupted. Raidou's render thread (entry 0x00357E10) kicks VIF1 DMA itself, so the DMA-end handlers
   (0x00357B10, 0x00358BD0) run on it and `iWakeupThread(itself)` was rejected as "illegal: self". Fix in
   `EeScheduler::wakeupThread`: from an interrupt this counts a wake-up, as on the real kernel.
5. **63 dropped library stubs:** the analyzer bound 213 library functions, but 63 of them (sceGsPutDispEnv, the
   CD stream controls, pad, memory card, SIF/DMA calls...) were not function starts for the recompiler, so the
   bindings vanished; a tail `j` to sceGsPutDispEnv then had no target. The override binds them by address through a
   trampoline that sets `pc = ra` first (a raw handler in the table loops forever when reached by `j`).
6. **PMODE 0 (magenta screen):** the runtime's sceGsSetDefDispEnv only filled DISPFB/DISPLAY, so the game's
   per-frame sceGsPutDispEnv switched both read circuits off. It now fills PMODE 0x66 and SMODE2 like libgraph.
   (sceGsResetGraph's HLE also writes PMODE/SMODE2 through pseudo-register ids 0x41/0x42, which are real GS
   registers, SCISSOR_2 and ALPHA_1; not fixed yet.)

**Where it is now (run 33-37):** boots in ~15 s through the camp/menu/map data to the title files
(`/title/title001.spr`, `title002.spr`), 13 EE threads, the render loop runs every frame (VIF1 DMA + VU1
microprograms at 0x0000 and 0x00A0, double-buffered DISPFB2 0x1038/0x1070, 512x224 interlaced frame mode), PMODE
0x66. The window shows black: VU1's kick program (0x00A0, XGKICK at VU PC 0x24F0) sends GIF packets from
0x1D40/0x2360 that the main microprogram (0x0000) should have built; at 0x1D40 there is no valid GIF tag
(NLOOP 27489, FLG 3), the runtime aborts the 64 KB packet ("VU1 reserved lower ... 0xFFFFFFFB" is that abort, not
an instruction), and nothing is drawn. Inputs to VU1 look right (UNPACKs to 0x0000/0x0C00 by TOPS, parameters at
0x3800-0x3FF0). Early in boot a large VIF1 stream also uploads "microcode" to 0x2D60 and MSCALs 0x10000/0x2AAA8,
which looks like a VIF parse desync.

## 6. First pictures: VIF/VU fixes, IOP -> EE RPC, an IPU (2026-11-23)

- **VIF1 DIRECT desync:** a GIF IMAGE transfer that outlives its DIRECT continues in the *next DIRECT's* payload.
  The runtime treated the raw stream after the DIRECT as pixels, swallowed the next DIRECT command and misparsed
  everything after it (bogus MPG/UNPACKs that overwrote VU1 memory).
- **VU1 jumps:** JR/JALR read the *current* VI. The runtime applied the conditional-branch hazard ("branch reads the
  VI value before the previous integer op") to jumps too; Raidou's microcode dispatches `XITOP vi1; IADDIU vi1,
  vi1, 0x1E; JR vi1`, which then looped forever (ITOP 0) or ran the wrong routine, whose garbage loop count filled
  all of VU1 memory with one qword. `tools/vudis.py` disassembles the microcode (ELF VIF stream at 0x3A9494).
- **IOP -> EE RPC:** SDFIOPFL (IOP) reads sound files through the game's EE file server (sid 0x66504F49) with
  sceSifBindRpc/sceSifCallRpc. ps2xIOP now parks the IOP thread, the runtime queues the request and wakes the EE
  server thread, ExecRequest runs the server function, and the reply goes back to IOP RAM. The override serves the
  queue in sceSifRpcLoop (0x3970A8). sceSifRegisterRpc reads cfunc/cbuf/queue from t0-t2.
- **IPU (new device, `include/runtime/ps2_ipu.h`, `src/lib/Kernel/IpuDevice.cpp`):** Raidou's movies are raw IPU
  streams (`.IPS`: IPU video + APCM audio) decoded by the game's own libipu player (BCLR, FDEC for headers, IDEC per
  picture, toIPU chain DMA ring of 8 x 8 KB, fromIPU 0xA000 qwords per frame). Implemented: lazy toIPU (D4) input so
  IPU_BP/IFC stay consistent for sceIpuStopDMA/RestartDMA, MPEG-2 intra IDEC (tables B.1/B.12-B.15, intra
  dequantisation + mismatch control, 8x8 IDCT, BT.601 CSC -> RGB32/RGB16, field DCT), FDEC, VDEC (MBAI, I type),
  SETIQ/SETVQ/SETTH, fromIPU (D3) output. sceIpuInit/Sync/StopDMA/RestartDMA are no longer stubs (the runtime's
  sceIpuInit HLE was hard-wired to another game's addresses). Result: the title movie decodes correctly
  (`logs/title_movie_ipu.png`, 640 macroblocks per picture).
- **Late RPC bind:** SDFSDMAN binds the EE "TRNS" server (sid 0x54524E53) once at start-up, before the EE thread
  registers it, so every ADPCM read failed ("sdfAdpcm : on memory file header err!(0)"). On hardware the bind's SIF
  round trip hides this. ps2xIOP now keeps the sid in the client (offset 0x10) and resolves the server on call.
- **SPU2 progress (new `ps2xIOP/src/emulator/core/iop_spu2.{h,cpp}`):** the 16-bit register file, 2 MB sound RAM
  (DMA ch4/ch7 at TSA, DATA port), and voices: KON starts at SSA, a voice walks 16-byte ADPCM blocks at its pitch
  (768 IOP cycles per 48 kHz sample), follows loop flags (LSA/ENDX), and raises IOP IRQ 9 (IRQINFO bit 2/3, cleared
  on read) when it fetches the block holding IRQA on a core with ATTR bit 6. AutoDMA transfers complete at the
  output rate. STATX bit 7 reads 1 ("DMA ready"): LIBSD's DMA handler polls for it. No samples are mixed yet.
  SDFSDMAN's movie ADPCM streamer (double buffer, sceSdSetSpu2IntrHandler + semaphore) now drains.
- **IPU BP at start codes:** when IDEC stops at a start code (SCD), BP is now byte aligned on it. The player reads
  IPU_BP to place the next picture (BCLR BP); an unaligned BP (end of the last macroblock) started picture 19 one
  bit early and the movie froze there.
- **Shown so far:** S-Force splash, the full title movie (t_loop01.IPS, 1000+ pictures), the title screen
  ("PRESS X BUTTON"), the title menu (LOAD GAME / NEW GAME / VIBRATION) and the load screen behind LOAD GAME
  (`test_run.ps1 -Keys "60:ENTER,80:ENTER,95:X"`).
- **Audio output:** the SPU2 model now decodes each voice's PS-ADPCM (filters, shift, loop flags), runs the ADSR
  envelope (ENVX), applies voice / AutoDMA-input / master volumes and VMIX routing (reverb-only voices at half level;
  no reverb, noise, pitch modulation or volume sweeps), and mixes 48 kHz stereo into a ring. The runtime plays it
  through a raylib audio stream (`PS2X_AUDIO=0` off, `PS2X_AUDIO_MUTE=1` silent, `PS2X_AUDIO_DUMP=x.wav` records).
  The SPU2 is clocked from real time (48000 samples per real second; `PS2X_SPU2_CLOCK=iop` uses IOP cycles,
  which run at ~40-60% of real time here), with an ~85 ms jitter buffer. Checked against the disc: the title movie's
  APCM track decoded offline from T_LOOP01.IPS and our output match in level (RMS ~5400 vs ~5300) and character.
  `test_run.ps1` runs are muted and record `logs\run<N>_audio.wav`; `-Sound` plays through the speakers.
- **Known audio gap:** during movies 10-25% of the output is short silences. The IOP and output are fine (no
  underruns); the streamer gets no data because the movie decodes at ~11-12 pictures/s (the file is 30 fps), so
  the EE demuxer's audio ring runs dry. This is the movie / IPU performance item below.

- **NEW GAME (2026-11-24):** `test_run.ps1 -Keys "70:ENTER,80:ENTER,90:DOWN,94:X"` (arrow keys now carry the
  extended-key flag; without it GLFW read DOWN as numpad 2). The game runs the opening event `e690` (script
  `/event/e690/e690/scr/e690.bf`, `/cutin/caution.tmx`, backgrounds `/e_haikei/e690/*.tmx`, music `ayashii.at3`) and
  X advances it. Seen: the night pier scene renders (~195 s); then mostly black with a dialogue box whose text is
  garbled vertical strokes. LOAD GAME scans `BASLUS-21431-smn-0..9` (none) and polls the card (expected).
- **3D is slow:** in the opening scene the VU1 interpreter (cycle-accurate: pipelines, exact FMAC results) takes ~88%
  of the EE thread: ~12 vblanks/s.

- **VU1 / GS speed, round 1 (2026-11-24):** opening-scene 3D from ~12.4 to ~23.6 vblanks/s, results unchanged:
  - VU1 pipelines: per-queue next-due cycles (flags, Q/P, stores, VF, VI, ACC) so commits only scan due queues;
    the clock skips commit/XGKICK work when nothing is due; XGKICK reset no longer zeroes 64 KB.
  - Decoded pairs precompute VF read/write lanes with latencies, VI read mask / written VI, ACC lanes; the hazard
    check and write marking use those lists.
  - VF/ACC writes are applied immediately when no shadowing is involved (the VU interlocks, so nobody reads them
    early); old-value copies and queueing only on the shadow path.
  - FMAC flags: a result with exponent 2..253 only sets its sign flag, no long-double recomputation; operand
    normalisation in SSE.
  - GS triangles: exact per-row span (double precision, padded by a pixel) instead of testing the bounding box.
  - Checks: `PS2X_VU1_VERIFY=1` runs every VU1 program twice (the fast path and the exact queued/exact-flag path)
    and compares XGKICK packets, VU memory and registers: 2.2 million programs, 0 differences. `PS2X_GS_VERIFY=1`:
    140,000 primitives, 0 differences.
  - `PS2X_SAMPLE=1` (new `RaidouSampler.cpp`): samples the EE thread every 1 ms and prints the top functions every
    10 s as `[sample]` lines (needs `-DPS2X_RELEASE_SYMBOLS=ON` for names).

- **VU1 / GS speed, round 2:** ~23.6 -> ~35 vblanks/s in the opening scene.
  - **GS thread:** GIF packets (PATH1/2/3), native image uploads and register writes are copied into a queue that a GS
    thread drains (each entry keeps the producer's FP rounding mode: XGKICK packets ran under VU1's round-to-zero).
    Every other GS entry point (presentation latch, StoreImage readback, VRAM reads, clears, debug panel) and every
    GS CSR read/write first waits for the queued work, so FINISH/SIGNAL/readbacks see the same state.
    `PS2X_GS_ASYNC=0` keeps the GS inline. 16 MB of queued work makes the EE wait.
  - VU1 flag queue is a ring in issue order (all entries have the 4-cycle latency); VI writes are immediate like VF
    (readers interlock, branches use the recorded old value). `PS2X_VU1_VERIFY=1` keeps the queued paths for the
    reference run: 0 differences.

- **Round 3 (GS fences, pacing, bands):** the opening event now plays through to the **name entry screen**
  (60 vblanks/s there); 3D stretches run at ~32-43 vblanks/s.
  - GS CSR reads/writes only wait for queued packets that write SIGNAL/FINISH/LABEL (checked when a packet is
    queued). Raidou reads CSR every frame (0x357F58) only for FIELD (bit 13), which the vblank code sets.
  - At each vblank the EE waits for the GS work queued before the previous vblank: the GS stays within one frame.
    Without it the EE ran 16 MB of queue ahead and the window hardly updated.
  - sceGsSwapDBuff's framebuffer clear is queued instead of fenced.
  - GS row bands: 4 bands per thread taken dynamically (triangle rows differ in width), split only from 8192 px.
  - VU1 skips FMAC flag computation when the loaded microcode has no MAC/status reader (FSEQ/FSAND/FSOR/FMEQ/FMAND/
    FMOR). Raidou's 3D microcode has one, so this doesn't help there.
  - Profiling: `PS2X_PROFILE=1` prints `[gs-async]` fence / vblank-wait / GS-busy shares and the call stacks that
    fence; `PS2X_SAMPLE=2` samples the GS thread instead of the EE.
  - What's left in 3D: the VU1 interpreter's per-pair work (run loop, hazard checks, pipelines, flags) is ~65% of the
    EE thread, the GS thread ~70-100% busy (triangle rasteriser). Next big step: recompile Raidou's VU1 microcode
    ahead of time (it is fixed, loaded from the ELF) instead of interpreting it.

- **Movie choppy after the GS thread (fixed):** with GS work off the EE, the title movie fell from ~23 to ~14
  pictures/s (it should be 30). Cause: when every EE thread waits, the scheduler slept until the next deadline
  (usually the vblank) and then ran the IOP for that whole stretch at once, so each EE <-> IOP exchange (movie audio
  and stream RPCs) took a full idle period. Inline GS work had kept the EE busy and hid it. The idle wait now runs in
  250 us slices and gives the IOP the elapsed time after each (`PS2X_IDLE_SLICE_US`, 0 = old behaviour): the movie
  runs at a steady 30.0 pictures/s, better than before the GS thread. Found with `[ipu-gaps]` (pictures came in
  bursts then 7+ empty vblanks), `[cdst-rate]` (the stream buffer was always full: the game, not the drive, was
  slow) and `PS2X_GS_ASYNC_MASK` (1 GIF packets, 2 native packed, 4 uploads, 8 register writes, 16 clears).

- **VU1 ahead-of-time code (tried 2026-11-24, correct but slower; shelved, off by default):** Raidou loads one fixed
  VU1 code image (hash 5b052fb121990f94, 1,884 pairs). The interpreter's per-pair step is now one template,
  `stepPairT<Aot, Upper, Lower>` (`src/lib/vu/ps2_vu1_step.inl`; `execUpperT` / `execLowerT` bodies in
  `ps2_vu1_upper.inl` / `ps2_vu1_lower.inl`), used by `run()` as `stepPairT<false>` (same speed as before).
  `PS2X_VU1_EMIT=1` writes generated C++ for the loaded image to `run/` (`zz_vu1_aot_<hash>.cpp` + 8 part files: each
  pair as a constant DecodedInstructionPair and its own `stepPairT<true, upper, lower>`, called from a table by
  pc / 8). Copying them into `deps/PS2Recomp/ps2xRuntime/src/runner/` (kept out of the unity build by CMake) makes
  `run()` use them while that image is loaded (`[vu1-aot] code image ...: ahead-of-time code`; `PS2X_VU1_AOT=0`
  interprets anyway). They are built from game data: never commit them (the working copy is in git-ignored
  `recompiled/vu1/`).
  - Verified: `PS2X_VU1_VERIFY=1` 60,000 VU1 programs, 0 mismatches; `PS2X_GS_VERIFY=1` 18,000 primitives, 0.
  - Speed: opening 3D at 15-20 vblanks/s vs 33-45 interpreted (same build). One switch over all pairs ran MSVC
    out of heap; 64-pair switches made it inline unevenly (up to ~80 KB of unfolded code per pair, 220 MB exe, 5.5
    vblanks/s); one function per pair is ~10 KB each and the hot loop no longer fits the caches. Samples spread over
    hundreds of pair functions plus the same pipeline / FMAC helpers. The interpreter's cost is the per-pair hazard
    and pipeline bookkeeping, which this still does; a real win needs a compiler that schedules stalls, pipelines
    and flags at generation time (a larger project).

- **VU1 compiler (2026-11-25): 3D field and battle at 60.** `src/lib/vu/ps2_vu1_compiler.cpp` replaces the shelved
  per-pair AOT. `PS2X_VU1_EMIT=1` writes `zz_vu1c_<hash>.h/.cpp/_p0..7.cpp` (and `vu1c_entries_<hash>.txt`) to `run/`;
  copy the `zz_vu1c_*` files into `deps/PS2Recomp/ps2xRuntime/src/runner/` and rebuild (only those files compile).
  Built from game data: never commit them (working copy in git-ignored `recompiled/vu1/c/`). `PS2X_VU1_AOT=0`
  interprets anyway; `PS2X_VU1_STATS=1` prints `[vu1c]` counts (compiled blocks, interpreted pairs, unexpected
  entries).
  - Blocks: leaders are branch targets, pairs after delay slots / E-bit delay slots, BAL/JALR return points and the
    program entries / JR targets seen at run time (the EMIT run records them and re-emits every 5 s when new ones
    show up; the image's 0x0010 `XITOP; IADDIU; JR` is a jump table on ITOP). 322 blocks, 1,884 compiled pairs, 2
    pairs through the interpreter (VF shadowing between the halves).
  - Same results as the interpreter, decided at generation time: stall checks only for lanes a write can reach in
    time (VF writes are 4 cycles, VI only ILW/ILWR; every pair takes >= 1 cycle; 619 of 4,670 kept), ready marks
    only where such a reader or an unknown successor follows (504 of 2,933), MAC flags only for FMACs an FMAND can
    see (walk back from each reader, candidates end at the first FMAC >= 4 pairs away; an unknown predecessor is a
    JR delay slot or the end of the previous program: 10 of 591 live, those run the interpreter's upper). The
    rest is SSE with the interpreter's exact path only for results with exponent outside 2..253. Stores go straight
    to VU memory; the XGKICK transfer is advanced lazily (before stores / kicks / at the end), copying the same bytes.
  - Dispatcher (`runCompiled`): an entry the generator didn't allow for interprets 4 pairs first (logged as
    `[vu1c] entry ... not expected`); fallback pairs call `stepPairT<false>`.
  - Verified: `PS2X_VU1_VERIFY=1` 5.4 million programs (title, opening event 3D), 0 mismatches; 0 interpreted pairs,
    0 unexpected entries.
  - Speed (same route, interpreter run161 vs compiled run166): opening event 23-45 -> 28-60, Training Hall field
    24 -> 60, tutorial battle 40 -> 60; render thread 3 went from ~89% to ~20% of the EE thread in battle.
  - Test runs: the faster game shifts the scripted route; name entry now at ~240 s (keys: X every 6 s 140-254, then
    `260:ENTER,266:X,272:ENTER,276:UP,278:X`, field X + W from 290; battle ~540 s).

- **GS rasteriser, round 4 (2026-11-25):** after the VU1 compiler the slow event scenes were GS-bound (GS thread
  96% busy). `PS2X_SAMPLE=2` + `[gs-modes]` in the fire scene: big trifans (~10-15k px each), bilinear, alpha-blended,
  z GREATER, T8 512x512 and T4 textures; per-pixel triangle loop 32%, write 11%, texel 9%, combine 7%, the generic
  T4 sampler ~12%, waiting for band workers 12%.
  - FastTexture: PSMT4 (`GSMem::PageTable4`), the CLUT decoded once per primitive of >= 1024 px, bilinear on four
    channels in SSE (same float operations per lane: a standalone test matched the scalar lerp on 160 M lanes in
    both rounding modes), each bilinear coordinate wrapped once; `combineTexture` force-inlined; triangle fog only
    interpolated with FGE. `PS2X_GS_NEWTEX=0` turns the texture parts off.
  - Row pool: workers and the GS thread spin ~2000 pauses before sleeping (a condvar round trip per primitive).
  - Opening explosion 28-47 -> 41-60, fire scene 20-29 -> 30-46 vblanks/s.
  - `PS2X_GS_VERIFY=1` now prints mismatches per texture format: PSMT4 0/22,171, CT32/CT24/untextured 0. PSMT8
    shows ~1.9% mismatched primitives **with or without** these changes (743/40,460 new vs 733/40,380 with
    `PS2X_GS_NEWTEX=0`): one 512x512 T8 texture (tbp 0x30FA, bilinear trifans, +-1 colour bytes, no overlap with the
    target), never reached by earlier verify runs. Likely the generic path's thread-local 8 KB texture page cache
    (refreshed only on TEXFLUSH) reading a texture the game redraws; the fast path reads VRAM directly. Unexplained.

- **GS rasteriser, round 5 (2026-11-25):**
  - **Triangle loop, four pixels at a time** (`drawTriangleSpanSse`): barycentric weights, the edge test, z (double),
    colours, fog, S/T/Q (or U/V), 1/Q and the bilinear coordinate / fraction maths in SSE, with the same float /
    double operations in the same order as the scalar loop (no FMA), so the output is identical; texel fetch,
    combine and the pixel write stay per pixel. Used when FastPipe (and FastTexture, if textured) apply;
    `PS2X_GS_NEWTRI=0` = old scalar loop. Verify: 0 mismatches in CT32 / CT24 / T4 / untextured,
    T8 still the pre-existing ~2% (837/40,801).
  - **Row pool race (fixed):** bands were handed out by a counter that the next primitive reset after setting its
    band count, so a worker still leaving the previous primitive could take a band of the next one before the reset
    (drawn twice, `remaining` decremented once too often or into the old counter). One test run (177) hung at
    ~20 s with frames stopped and the process alive; most likely this. Bands are now claimed by a compare-exchange on
    a (job number, next band) ticket, job parameters in two parity slots. No hang in the next 4 runs.
  - A/B on the same build (runs 180 / 181, NEWTRI=0): opening explosion 41-57 -> 48-60 (mostly 60), fire scene
    25-38 (avg ~31) -> 31-45 (avg ~37) vblanks/s. The GS thread is still ~90% busy there.

- **Event music + MMI recompiler fix + dialogue box bars (2026-11-27):**
  - **How the event music is played:** not by the IOP driver (that is the title / battle stream path: EE SIF cmd
    `21 xx`, then SDFSDMAN fetches 0x200-byte blocks from the EE server "SNRT", fno 6 / 7 / 8). Event tracks
    (`/soundat3/ayashii.at3` etc., raw ATRAC3: frames start 0xA2) are loaded whole into EE RAM and **decoded on the
    EE** (thread 12, decoder library at 0x37Exxx-0x381xxx, MMI fixed-point), 4 KB halves DMA'd (0x1D0030 =
    sceSifSetDma wrapper) into an 8 KB IOP ring at 0x18A480, played with `sceSdBlockTrans(core 1, LOOP)` through
    `sceSdRemote` and paced by `sceSdBlockTransStatus`. Three bugs, all needed:
    1. `sceSdRemote` is HLE (Stubs/Audio.cpp) and its BlockTrans only faked a position. Now it drives the IOP's SPU2:
       `IopSubsystem::sdBlockTrans / sdBlockTransStatus` -> `Spu2::startBlockTrans`: core 1's PCM input pulls the
       next 0x400-byte block (256 L + 256 R) from IOP RAM when it runs dry; the status is (half << 24) | address of
       the block playing, so the game refills the other half. `raidouIopSubsystem()` (ps2_runtime.cpp) is the
       stub's way to the IOP (same host thread as the EE).
    2. **AVOL** (core input volume) was decoded like a voice volume (15-bit), so 0x7FFF read as -2: PCM input silent
       for every game. AVOL is a plain signed 16-bit register.
    3. **MMI HI/LO in the recompiler were wrong** (the decoder output was a 16-sample repeating pattern, every sample
       doubled): HI / LO are 128 bits on the R5900 (`ctx->hi/hi1`, `lo/lo1`), but PMADDH / PMULTH / PHMADH /
       PMSUBH / PHMSBH / PMADDW / PMSUBW / PMULTW / PMULTUW / PMADDUW / PDIV* summed all lanes into one 64-bit
       value, and PMFHI / PMFLO / PMTHI / PMTLO / PMFHL / PMTHL moved 32 or 64 bits. Also wrong: PEXEH / PEXCH /
       PEXEW / PEXCW / PROT3W / PREVH (shuffle orders), PINTH / PINTEH, PABSW / PABSH (read rs, no saturation),
       PADDUH / PSUBUH (no saturation), PSLLVW / PSRLVW / PSRAVW (operands swapped, all 4 words, no sign
       extension), PSLLH / PSRLH / PSRAH (sa not masked). New runtime header `include/ps2_mmi.h` (lane-by-lane,
       from the EE Core Instruction Set Manual); the generator (ps2xRecomp mmi_translation_helpers.cpp /
       mmi_translator.cpp) emits calls to it. `tools/mmi_test/build.bat` checks 45 hand-worked cases plus 200k
       random PADDSW / PSUBSW / QFSRV against scalar references (all pass). Regenerating the game changed 16 files:
       the ATRAC3 decoder and 5 game functions that used the shuffles (0x108730, 0x108D40, 0x11E588, 0x1B8BC8,
       0x2292D8). **The patch now includes ps2xRecomp**: regenerate it with
       `git -C deps/PS2Recomp diff -- ps2xIOP ps2xRecomp ps2xRuntime/include ps2xRuntime/src/lib ps2xRuntime/CMakeLists.txt`
       (`git add -N` new files first), and after a recompile run `tools/sync_recompiled.py`.
  - Result: the opening event's music plays (run 191: smooth stereo PCM, the spectrogram shows notes with vibrato;
    before, the core input was silent). **The battle music plays too** (run 202): `battle01.at3` goes through the
    same EE decoder + block transfer path (loaded, `[spu2] core1 block trans` right after). The EE command
    `21 B0 011CBC00 .. 0010289C` sent just after it is not the battle music (no SNRT request follows it);
    what it is remains unknown.
  - Test route: `tools/test_route.py <seconds>` prints the `-Keys` list for `tools/test_run.ps1` (dialogue X
    presses, name entry at ~262 s: X, Start, X, Start, Up, X; then X + W in the field). Training Hall ~480 s, the
    tutorial battle ("Undead Zombie appeared!") ~530 s.
  - **Dialogue box bars (fixed):** the box body sprites use TEST = 0x4101B: ZTE = 0 (depth test off) with ZTST =
    GEQUAL. The rasteriser ignored ZTE and depth-tested the box against the 3D scene, so it was only drawn where the
    railing behind was farther away: vertical bars below the text (and hidden text lines). `effectiveZtest()`: ZTE
    off = ALWAYS. Found with `PS2X_RECTDUMP=<s>,x0,y0,x1,y1` (primitives meeting a field-coordinate rectangle, with
    the row-205 "stripiness" before each one, and their textures as PPM) and `PS2X_FBDUMP=<s>,<fbp>,...` (frame
    buffers as PPM). Times count from the first primitive (~5 s after launch); the frame buffers are 512x224 fields.
  - Debug kept (rate-limited): `[snrt]` stream-server calls, `[sdremote]` libsd transfers, `[spu2] block trans`.

- **Frame pacing fix + GPU renderer start (2026-11-27):**
  - The field / battles repeated 3-17 frames/s (game drew 43-57 new frames/s at 60 vblanks; `[display]` line in the
    log now shows presents vs new frames and EE idle per vblank). Cause: the EE scheduler's idle-loop skip jumped the
    EE clock to the next deadline after two 'alone' slices (real work too), and the pacing wait froze all guest
    threads until that vblank's host time. Now host pacing ON and the skip OFF by default (EeScheduler ctor;
    `PS2X_HOST_PACED=0` / `PS2X_IDLE_SKIP=<prio>` restore). Run 210: Training Hall + battle a steady 60 new frames/s,
    title movie still 30 pictures/s. The fire scene stays GS-bound (~36-40).
  - GPU renderer (WIP, off by default): `src/lib/gs/gs_gl_backend.cpp`, OpenGL 3.3 core on a hidden shared GLFW
    context on the GS worker (OnRenderThreadStart hook). Keeps GSCpuBackend as VRAM owner + per-primitive fallback,
    render targets per FBP/ZBP, page generations for sync, indexed textures + CLUT in the shader, dual-source blend
    table, alpha-test fail passes. `PS2X_GS=gl` / `PS2X_GS=compare` (compare logs per-frame pixel differences).
    Fixed since: page generation 0 doubled as 'never uploaded' (every draw re-uploaded its target); the GL thread
    is the GS worker (frontend hook, not the first drawing thread); triangles grow by 1/500 px so pixel centres on
    an edge count as inside like the CPU's barycentric epsilon. Compare mode (run 213): pictures match, 3D scenes
    differ by <= 8 levels in most pixels (blend / filter rounding), one letterbox-edge row still differs.
    `gl` mode (runs 216, 221): correct pictures through the opening, name entry, Training Hall and battle; the
    fire scene at 60 new frames/s (CPU renderer ~40). Still to do: no per-frame read-back (present from GL),
    lines / 16-bit targets / DATE / Ad blending on the GPU, test on weak hardware.
  - **Encounter-start crashes (fixed?):** in `gl` mode the game sometimes jumped to 0x3F800000 / 0xC1A00000 (VU0
    vector values) right after loading ENCOUNT.EPL: 0x21DF20 walks an object list storing VU0 vectors (sqc2) and
    dispatching through 0x21CFD8, and the list changed under it. The scheduler round-robined equal-priority
    threads at time-slice ends, which the PS2 kernel never does; now only a strictly higher-priority ready thread
    takes over at a slice end (`PS2X_TIME_SLICE_RR=1` = old). Run 221 (gl) got through the encounter and battle;
    CPU run 222 unchanged (60 new frames/s, battle). Only one gl run since, so not proven.

- **Walking through the battle arena walls (fixed 2026-11-28):**
  - In the tutorial battle Raidou walked through the hall's walls, out of the arena (user report). The test route
    that taps Up + attack through the battle went out 5/5 times (runs 210, 217, 222, 232, 233). Not frame pacing:
    `PS2X_HOST_PACED=0` (run 233) went out too, and so did run 232 with the T0 shadow below.
  - Cause: the recompiler translated FPU `CVT.W.S` as round-to-nearest (`nearbyintf`). The EE always truncates
    toward zero and saturates at +-2^31; ee-gcc emits `cvt.w.s` for every `(int)float` cast (1,279 places in this
    game), so cell indices and the like were off by one about half the time, negative values included. Now
    `ps2_cvt_w_s()` in ps2_runtime_macros.h. The header is in every recompiled file: the whole game rebuilds
    (~17 min at -j 12). Runs 234 (CPU) and 235 (gl), same route, encounter at the same pad read as run 232:
    Raidou stays inside, pressed against the wall with the zombies on him (and they can reach him now).
  - Test tools: `PS2X_INPUT_SCRIPT=<absolute path>` replays pad input clocked by scePadRead calls (all ports
    counted, applied to port 0): lines `<read> <button> <hold reads>`, buttons X C Z V UP DOWN LEFT RIGHT START
    SELECT L1 R1 L2 R2 LSU LSD LSL LSR. `tools/pad_log_to_script.py logs/runN_err.txt > run/x.txt` turns a run's
    `[raidou-pad]` log into a script (run/route_cpu222.txt: new game to the end of the tutorial battle). Runs
    aren't fully deterministic: the encounter comes anywhere from read ~42,600 to ~56,500.
  - Also in: EE timers in HBLANK mode (T0, mode 0x83, the game's frame-time meter) read from a shadow that
    follows the vblank clock smoothly (`PS2X_HBLANK_TIMER=0` = old), `[ee-timer-read]` counts, a memcpy bad-size
    log with the caller.
  - **Fixed since (see "Encounter-start / after-death crashes" below):** run 235 died in the battle, then a null
    indirect call at 0x21CDF4 (caller 0x21CDB8,
    same object code as the encounter crash's 0x21CFD8) left it on the results screen. CPU run 234 died at the
    same point and restarted the tutorial correctly. The game does no GS -> EE read-backs (no StoreImage, no
    local -> host transfers), so it's timing: next, the guard + write-watch on the object record.

- **Instruction-semantics audit (2026-11-28):** after the CVT.W.S find, a read-only audit of every EE instruction
  family in ps2xRecomp (FPU, VU0 macro, MMI, core) against the hardware, each finding re-checked against the game's
  code (counts are sites in recompiled/). Fixed (recompile + full rebuild):
  - **SQRT.S read fs instead of ft.** The EE encodes the source in ft (fs is always 0), so all 57 sites computed
    sqrt($f0); 18 have ft != 0 and were wrong: distance / normalise / matrix-to-quaternion helpers and 0x128580,
    "put a point on a circle of radius R" (9 object-update callers).
  - **sin / cos (double) returned their argument.** ee-gcc passes C doubles soft-float in 64-bit GPRs ($a0 / $v0);
    the stubs read $f12 / wrote $f0. Used by a 2D rotate (0x2E9218: steering, rotated half-extents). sqrt, ceil,
    floor, fabs stubs fixed the same way (LibC.cpp ps2SoftDouble*).
  - **BLTZ / BGEZ / BLEZ / BGTZ (+likely/AL) tested the low 32 bits;** the EE tests all 64. Broke soft-double
    add/sub (_fpadd_parts bltzl at 0x38589C) and a double->u64 conversion. 4,639 sites now GPR_S64.
  - **Delay slots past a function's end became NOPs** (the analyzer starts the next function on them): 7 real
    instructions dropped, among them `addiu sp,sp,0x10` after `j` at 0x35662C (heap code) and `addiu sp,sp,0x40`
    after `jr ra` at 0x353074. function_emitter now decodes the real word from the ELF.
  - **LQ / SQ / LQC2 / SQC2 ignore address bits 3..0** on the EE; ours used them (sub_001C6D08 stores at node+0x2C /
    +0x3C wrote 16 unaligned bytes). Masked in translateMemoryRead/Write.
  - **VCLIPw** compared against signed w and put the - flags in the even bits (14 cfc2 vi18 reads, render culling);
    **VLQI / VSQI / VLQD / VSQD / VILWR / VISWR** read EE RAM at a small address instead of VU0 data memory
    (0x11004000; skinned-vertex path 0x367688); **VDIV / VSQRT / VRSQRT** now use the PS2 helpers (x/0 = +-max,
    sqrt|x|, VRSQRT's numerator was ignored); **FPU compares** order the bits (exponent 255 is a number, denormals
    are 0) instead of host floats; **MOVZ / MOVN** copy 64 bits, not 128.
  - Not done (low): EE FPU / VU round toward zero (host rounds to nearest), VFTOI positive overflow gives
    0x80000000 instead of 0x7FFFFFFF, VU0 registers are per guest thread (one set on the EE).
- **DI / EI honoured by the scheduler (2026-11-28):** the recompiled DI / EI only flipped ctx->cop0_status.EIE and
  nothing read it, so the dispatcher delivered interrupt handlers and preempted threads at checkpoints inside the
  game's DI sections (libkernel DIntr 0x39BCF0 / EIntr 0x39BD38 around the heap, e.g. the free-list walk in free()
  0x356A28). Now `guestInterruptsMasked()` (EIE clear, or inside an Interrupt / Alarm / GsCallback / SifCommand
  invocation) holds back handler starts, preemption and event checkpoints until EI; a stretch over ~10 ms of EE
  cycles logs `[di]` and stops holding (once in runs 236-250, a finished invocation; those no longer count).
  `PS2X_HONOR_DI=0` = old. On its own it did not fix the encounter crashes (run 236), see below.

- **Encounter-start / after-death crashes = heap double free from a load race (fixed 2026-11-28):**
  - Symptom: (mostly with the GPU renderer) a jump to 0xC1A00000 / 0x3F800000 or a null JALR in the battle object
    code (dispatcher 0x21CFD8 / 0x21CFA0, destroy 0x21CDB8) at an encounter start, or on the results screen after
    a death. The object record (+4 = type, index into the table at 0x4029F8, stride 40) had been overwritten.
  - Found with two new debug aids: `PS2X_WRITE_SHADOW=1` (last writer of every EE RAM word: guest PC of the store,
    or 0x80000000|caller ra + op for memcpy/memset/CD/SIF/SPR-DMA writes, plus the vblank tick; dumped by the
    `[guest-branch:missing-target]` report around a0/a1/s0-s3 and s1[0x90]) and `PS2X_HEAP_CHECK=1` (live set of
    the game's small-block heap, alloc 0x356948 / free 0x356A28 / init 0x356B88; logs a block handed out while
    live or freed twice, with its history and the return addresses on the stack). NOTE: `j func` tail calls are
    emitted as direct C++ calls, so function-table hooks (replaceFunction) miss them; the heap hooks are calls
    patched into the generated alloc/free (tools/instrument_heap.py, a local edit of recompiled/).
  - The shadow showed the battle record (from 0x21CCC0, 0x2C bytes) and an object initialised by 0x1DD088 sharing
    one 0x40 block in the same frame; the heap check found the cause frames earlier: the file-load request of
    ENCOUNT.EPL (and its path string) freed twice, once by the CD loader thread 6 (load callback 0x1D3E38 /
    0x1D4080, event 7: release request 0x36DE48, clear job+0xC, job state 6) and once by the main thread 9
    (0x1D36F0 / 0x1D3768: state 6 and job+0xC set -> release again). Who set job+0xC again after the callback
    cleared it: 0x1D45D0, the delay slot after `jal 0x36DB68` in 0x1D4508 ("start next job"), which stores the
    new request into the job only after the queue call returns. When the main thread was kept off the CPU
    across a vblank inside that window (GPU mode: render thread), the loader got its data at that vblank and
    finished the whole job first. On the PS2 the drive's seek (tens of ms) always leaves time for that store.
  - Fix: sceCdStStart / StSeek now cost a seek: no stream data for `PS2X_CD_SEEK_VBLANKS` (default 2) + up to 4
    more vblanks by distance (CD.cpp cdSeekVblanks). 0 = old behaviour. Before: 10 of 12 gl route runs crashed or
    double-freed (runs 235-247); after: runs 248-251 clean (battle, death, tutorial restart, second battle).

- **Battle speed, round 1 (2026-11-28): EE thread spare time per vblank in battle 3.1 ms -> 10.4 ms.**
  - Before (run 254, gl): battles 48-57 new frames/s. The game's own code was a small part of the EE host thread;
    the sampler (`PS2X_SAMPLE=1`) showed VU1 ~34% (interpreter helpers still called from compiled code, compiled
    blocks, VIF1), SPU2 mixing ~10%, IOP stepping ~7%, log writes ~6%, waits/wakes ~12%.
  - Analysis and the changes were made by agent workflows (7 analysts + adversarial reviewers, then 5 implementers
    with disjoint files + reviewers); every change is exact or behind a switch, with a check mode:
    - **Logs:** the `[vif1] MSCAL` debug counting (std::map per VU1 program + 18 unbuffered writes per line) is off
      (`PS2X_LOG_VIF1=1`, or `PS2X_DEBUG_LOGS=1` for all debug logs); `int` log counters that would wrap after 2^31
      events (then log every VIF1 command) are 64-bit; IOP log lines are one write; `[spu2-voices]` per-voice lines
      need `PS2X_LOG_SPU2_VOICES=1`; `[gs-prim]` needs `PS2X_LOG_GS_PRIM=1`; `[ee-sample]` every 20000 dispatches
      (`PS2X_EE_SAMPLE_EVERY`); `[iop-sample]` every ~11 s (`PS2X_IOP_SAMPLE_CYCLES`).
    - **IOP:** exact idle horizon: when no IOP thread, timer, DMA or callback can be due, runCycles is O(1)
      (epoch-validated cache; `PS2X_IOP_IDLE_CACHE=0` off, `PS2X_IOP_BATCH_VERIFY=1` checks every fast path).
    - **SPU2:** inline step gate (`PS2X_SPU2_GATE`, IOP cycles, default 768; exact in `PS2X_SPU2_CLOCK=iop` mode,
      real-time mode mixes at most ~1 sample later), Off voices only move their fetch position (`skipSilent`),
      voice-major chunk mixing, a power-of-two PCM ring, cached IRQ block; a voice parked on a one-block loop (18
      silent core-0 voices sit on 0x2800 at pitch 0x3FFF) skips its no-op block ends. `PS2X_SPU2_VERIFY=1` runs the
      old per-sample mixer as a reference on every advance.
    - **EE scheduler:** no unordered_map lookup per checkpoint for GIF_STAT FQC (`PS2X_FQC_VERIFY=1`); early out in
      processPendingEvents (`PS2X_EVENT_EARLY_OUT`, 2 = verify); no clock read per dispatch; kernel snapshot only on
      demand; vblank deadlines are met with a high-resolution waitable timer + short spin instead of a condition
      variable (late by 0.5-2 ms before, ~0.2 ms now; `PS2X_IDLE_SPIN_US=0` = old waits). `[vblank-rate]` now shows
      vblank lateness, checkpoints/s, dispatches/s, throws/s; `[prof]` uses rdtsc (PROFILE=1 no longer skews).
    - **GS queue:** the EE notifies the GS worker only when it is parked (was one wake syscall per XGKICK packet,
      ~170k/s), the worker spins 30 us before parking (`PS2X_GS_ASYNC_SPIN_US`), rounding read from MXCSR; the GIF
      arbiter hands a lone packet straight through (no vector, sort or std::function).
    - **VU1:** VU1 generator 2: inline exact FMAC fix-ups (zero results used to take the exact double path), inline
      CLIP, 16-byte partial-dest stores, vectorised FTOI, self-looping blocks; runtime: bulk XGKICK transfer, skip
      resetScheduler clears that cannot matter, MXCSR instead of fesetround. Switches `PS2X_VU1_BULKXG`,
      `PS2X_VU1_RESETSKIP`, `PS2X_VU1_MXCSR`, `PS2X_VU1_FASTFIX` (0 = old); checks `PS2X_VU1_FLUSHCHECK`,
      `PS2X_VU1_RESETCHECK`, `PS2X_VU1_FIXCHECK`, `PS2X_VU1_VERIFY`. Generator 2 output was re-emitted (run 256) and
      copied to src/runner; the generator-1 files are kept in `recompiled/vu1/c_gen1/`.
    - **VIF1:** UNPACK fast path (`PS2X_VIF1_FAST=0` off, `PS2X_VIF1_VERIFY=1` compares with the general loop).
  - Checks: run 255 (all check switches): SPU2 reference 0 mismatches, IOP fast path 0, VIF1 181M UNPACKs 0, VU1
    fix-ups 2 billion calls 0, resets 0 violations, event early-out 0. Run 257 (`PS2X_VU1_VERIFY=1`, generator 2):
    21M programs, 0 mismatched.
  - Result (run 258 vs 254, same route): battle 1 and 2 at 60.0 new frames/s (lowest 5 s window 59.2), EE idle per
    vblank 10.4 ms (was 3.1); field 12.0 ms (was 5.9). `[prof]` EE idle in battle ~52%. Audio levels match.
  - `PS2X_SAMPLE_LINES=1` adds `[sample-line]` lines (hottest source lines) to the sampler; `PS2X_SAMPLE=123`
    samples the EE, GS and VIF1-worker threads in one run.

- **Battle speed, round 2 (2026-11-28): VIF1 DMA + VU1 on a worker thread (`ps2_vif1_worker.cpp`, `PS2X_VIF1_WORKER`).**
  - The render thread (0x35BED0) kicks one VIF1 chain per frame (~1 MB, ~2.4k VU1 programs); all of it ran inside
    the guest's D1_CHCR store. Now the EE still walks and snapshots the chain and completes the DMA at that store
    (STR=0, CIS1, the DMAC cause-1 handler: exactly as before), and the worker runs VIF1 + VU1 + XGKICK/PATH1 +
    DIRECT/PATH2 on the snapshot. What the game reads after a kick comes from EE state: CHCR (tag ID), VIF1_STAT
    (m_ioRegisters), GIF_STAT M3P (a header-only pre-scan of the chain on the EE mirrors MSKPATH3).
  - Every EE path that could see or reorder with worker output drains it first (`ps2vif1w::drain(site)`): EE GS
    enqueues/uploads/clears, vsync present, fences and CSR, PATH3 / masked-PATH3 / native GIF chains, the GIF branch
    of processPendingTransfers, VU1 memory mapping, VIF1 register / FIFO writes, reset, rebind, shutdown, queue
    limit (4 jobs or 32 MB). GS threads never drain; the worker never waits for the EE. The worker keeps
    round-toward-zero; PATH2 packets carry the EE's rounding as before. VU1-capturing debug modes (PRIMDUMP,
    VU1_EMIT, VU1_VERIFY, VU1_FLUSHCHECK, GS_ASYNC=0) force the old synchronous path. `PS2X_VIF1_WORKER=0` = old
    path, `=2` = hand-off and wait at once; `PS2X_VIF1_WORKER_VERIFY=1` checks each job against the pre-scan;
    `[vif1w]` line every 5 s (jobs/s, worker busy %, job ms, EE waits per drain site); `PS2X_SAMPLE=3` samples it.
  - Run 262 (gl, route): battles 60 new frames/s, EE idle per vblank 13.6 ms (round 1: 10.4; before: 3.1), `[prof]`
    EE idle ~82%; worker 60 jobs/s, busy ~23%, job 3.8 ms avg (max 5.7), EE waited 0 ms/s; verify 0 mismatches;
    both battles, death and restart fine; screenshots match run 258.

- **Purple (magenta) screen at boot (fixed 2026-11-28):** until the game sets up its display (~5 s of boot) there is
  no latched PS2 frame, and the host presenter filled the window with a magenta debug placeholder (upstream). Now
  black, as a PS2 shows then (ps2_runtime.cpp, frame upload). Run 266: black at 2/4/6 s, title by 12 s.
- `PS2X_CHAIN_DUMP=<s>,<n>[,<s>,<n>...]` (ps2_vif1_worker.cpp): writes <n> consecutive VIF1 jobs after <s> seconds
  to `run/chaindump/` (chain bytes + segments, VU1 data before the job, the GIF packets it produced, VU1 code).
  Game data: local only.
- **GPU presenter (2026-11-29, `PS2X_PRESENT=gl`, default with the GL GS; `cpu` = old path):** the GL backend composes
  the latched display (PMODE/DISPFB/DISPLAY rules of the CPU path, as a shader) into a ring of 6 640x512 textures
  with fences; the raylib window shares them and draws the newest finished one with VSync at the monitor refresh
  (no 60 cap; safety cap 2x refresh; `PS2X_PRESENT_VSYNC=0` = old 60 cap). No per-frame VRAM read-back for
  presentation any more (read-backs 300 -> 20 per 5 s). Frames the GPU cannot compose fall back to the CPU
  composition for that frame. `[present]` line: Hz, presents, new frames, repeats, GPU/CPU composed, latency.
  Hook for a later interpolator (gsGlPresenterSetInterpolator) and one display-aspect function
  (gsPresentDisplayAspect). Run 267: 100 Hz monitor, 100 presents/s, 60 new frames/s, all GPU-composed, battles
  60; run 268 (cpu presenter) screenshots match.
- **16:9 mode (2026-11-29, `PS2X_WIDESCREEN=1`, the launcher's Display page; 0 = exact 4:3 behaviour):**
  - Study (agent workflow, reports kept out of the repo): the whole 3D projection comes from 0x003686B0 (camera in
    a0; P at +0x30, only P[0][0] scales x; aspect +0x04 = 1.165, W +0x18 = 512). Cameras: main 0x3AD460, overlay
    0x3AD810, offscreen 0x3AD640 (render-to-texture, never touched). Every EE/VU0/VU1 cull and clip derives from P.
  - Default `PS2X_WIDESCREEN_MODE=b`: the hook divides W by 0.75 around the call for the main and overlay cameras
    (wider frustum, screen scale 341.33), so all EE-computed screen positions stay in the game's own extended 4:3
    space; the GS then squeezes every draw into the 512-wide frame (x' = cx + 0.75 (x - cx), cx = display centre)
    except fills, fades, the letterbox, the tint grid and copies of frame pixels (classification in GS::vertexKick
    on the batch copy, decided per PRIM/state write; overlay phase from the frame's Z-only full-frame sprite). Mode a
    = widen P only and keep PATH1 (3D-anchored 2D lands off-centre).
  - Painted backgrounds: the cell test in 0x1570C0 / 0x1578A8 and the marker test in 0x159C70 compared x with
    0/512; 25 config `[patches]` in raidou_analyzer.toml make them (and the particle cone 0x242AD4, the camera-follow
    scale 0x13D008) read their bounds from a table at guest 0x7FF0 that the overrides fill (game values when off).
    The painting is only ~630 px wide (16:9 needs ~683): `PS2X_WIDESCREEN_FIT=1` crops a frame to the columns the
    painting covers (smoothed, between 4:3 and 16:9); default shows black there.
  - Output: per frame "wide" flag in GS order -> ring entry aspect; IPU movies and frames without the widened 3D
    are shown 4:3 pillarboxed. Window 1600x900 (`PS2X_WINDOW=WxH`), F11 unchanged. `PS2X_WS_LOG=1`: `[ws]` counts.
  - Regenerating the game code is needed for the patches (ps2_recomp + tools/sync_recompiled.py = a full rebuild).
  - Runs 269 (4:3, unchanged, battles 60), 270 (16:9) and 271 (FIT): battles and the cutscene fill 16:9 with correct
    proportions, HUD/text boxes keep their shape inside the 4:3 centre, movies pillarboxed; along the route the
    painting always covered the full width.
- **Frame interpolation (2026-11-29, `PS2X_INTERP=1`; 0 = exact GPU-presenter behaviour):** the game logic runs per
  vblank, so more than 60 frames/s of game would be fast-forward; instead the window shows in-between pictures at the
  monitor refresh (only with VSync limiting the loop, render-ahead 1 and a monitor above 61 Hz; else off, reason
  logged).
  - Recorder (GS worker, gs_gl_backend.cpp): per displayed buffer a "take" = GPU copies of its colour + up to 4 depth
    targets before the first draw, then every GL batch (state, blend, CLUT, the exact texture name sampled: a texture
    re-decoded while a live take sampled it gets a new name, the old one is kept until the take is returned) and its
    vertices (after the 16:9 squeeze) with keys from the frontend (path, packet ordinal, XYZ ordinal incl. ADC).
    Takes that cannot be replayed are shown as real pictures: read-backs (render to texture, movies), uploads into
    the target, CPU fallback draws, CPU/merged composition, limits (192 MB, `PS2X_INTERP_MEM_MB`).
  - Replayer (window thread, raylib's context, own programs/VAO/FBOs): the newer take re-drawn with each paired
    vertex moved from the older picture's position (screen space; Q linear, S/Q T/Q as ratios; colours of the newer
    one, `PS2X_INTERP_COLOR=1` blends them) and composed like the ring picture. ~0.3 ms CPU / 1-2 ms GPU per picture.
  - Pairing (analyse()): keys renumbered per take (n-th packet of its path in the take: raw ordinals counted from the
    latch and included packets drawn elsewhere, so the background paired nothing in every other pair); packets
    aligned by ordinal, a 3D packet kept only if its first triangle's texture coordinates match (else nearest fit
    within 16: one added/dropped packet shifted all later ones); vertices by key + texcoords (2 texels), triangles
    of packets whose count changed by texcoord triple. Motion statistics only from vertices on screen (scissor + 16
    px: off-screen vertices near the camera plane swing by tens of px). Blended primitives (flames, particles) that
    moved farther than their own size are drawn at the newer position (the pairing took another particle). Per
    texture group: under 80% paired -> drawn at B (clipped models at the screen edge); a jump (> 24 px from rest,
    reversal of a real common motion, > 72 px) -> drawn at B. Whole-picture cut (newer picture shown): under half
    pairs, motion-snapped groups hold a quarter of what moves on screen, or the moving 3D vertices' median > 24 px.
    `PS2X_INTERP_SNAP_PX`, `PS2X_INTERP_SNAP_SHARE`.
  - Scheduling (ps2_runtime.cpp): a refresh clock phase-locked to the swaps; each refresh shows guest time = clock -
    D (D adaptive: 16.7 ms + p95 lag to the picture being complete + 2 ms, slewed 0.5 ms per refresh; ~28 ms here;
    `PS2X_INTERP_DELAY_MS` fixed, max 3 frames); never extrapolates (late = newest real picture). Cost: the picture
    reaches the screen ~10 ms later than without (vblank -> GPU done 26 vs 16 ms).
  - Debug: `[interp]` line (in-between/s, replayable % and reasons, paired %, cuts by reason, replay CPU/GPU ms,
    memory) + GS-side read-back / re-decode times; `[present]` interp part (D, added latency, holds, missed
    refreshes). `PS2X_INTERP_CHECK=1` replays a real picture at t = 1 every 2 s and compares (near-exact: typically
    10-70 of 115k pixels differ by 1-6 levels in 3D scenes, exact in 2D; `PS2X_INTERP_CHECK_DUMP=1` writes the first
    12 as PPM). `PS2X_INTERP_LOG=1`: `[interp-pair]` group lines for cut pairs. `PS2X_INTERP_DUMP="s,n;s,n"`: n
    in-between pictures after s seconds as PPM triptychs (older / in-between / newer) to run\interp_dump\.
  - Runs 272-277 (100 Hz monitor, the route to the end of the tutorial battle): the game at 60 new frames/s
    throughout, no missed refreshes, no over-budget pauses. 3D scenes 99-100 in-between pictures/s; whole run avg
    87/s (movies, still screens and render-to-texture frames show real pictures). False cuts 9.3/s (run 272) -> 0.2/s
    (275, 276 = 16:9 mode + interpolation); pairing work 78 -> 58/s (= latches: three cached pairs, the oldest
    replaced). Dumps (273/274) showed the fixed artefacts: flames with shapes neither picture had (particles paired
    with other particles), groups that never blended in every other pair (latch-relative keys). Run 277: off = as
    before. `PLAY_RAIDOU.bat` turns it on (`set PS2X_INTERP=0` first to turn it off); 60 Hz monitors: no effect.
- **Render scale (2026-11-29, `PS2X_RES_SCALE=N|auto`, GPU presenter only; default 1 = exactly as before):** every GL
  render target, depth target, interpolation target copy and presentation texture is N x N times its GS size
  (gs_gl_backend.cpp; `auto` = the smallest N whose 448 lines reach the primary monitor's height, 1080p 3, 1440p 4,
  2160p 5, at most 6; N capped by GL_MAX_TEXTURE_SIZE / 2048). Nothing GS-side changes: vertices, scissor, page
  ranges and local memory stay in GS pixels (`uTarget` = GS size; viewport and scissor x N).
  - Local memory <-> target syncs (uploads, read-backs) go through a GS-sized staging texture + a nearest-filter
    blit: up = each pixel repeated, down = the sample nearest each GS pixel's centre. In 3D play there are none (0
    read-backs / uploads per 5 s); menus, the title and screen transitions (render to texture, "texture reads its
    target" CPU fallbacks) still read back, so those effects work at GS resolution, as before.
  - Sprites sample their texture at the GS pixel centre (fragment shader: stq + dFdx/dFdy x the offset to the
    centre; a sprite's two triangles share one affine plane, so this is exact): 2D art, text, the painted
    backgrounds and their tiles look exactly as at 1x (no bilinear seams between tiles, no softened text);
    triangles (3D) use the fragment's own coordinates.
  - Presenter: the compose shader works in GS pixels (`uScale`: GS pixel = output / N, sub-pixel offset into the
    target); CPU-composed frames are blitted up; GsPresentPicture sizes are texture pixels, the aspect comes from the
    GS size. Frame interpolation's scratch targets / viewport / scissor follow; its memory cap default scales with N
    squared (192 MB x N^2, at most 4 GB; `PS2X_INTERP_MEM_MB` still wins).
  - Window: a picture with more pixels than its place on screen is drawn with an area filter (k x k bilinear taps
    over each screen pixel's footprint, ps2_runtime.cpp) instead of one bilinear tap; smaller pictures as before.
  - Runs 278-281 (4090, 100 Hz, route to the end of the tutorial battle): 3x / 4x play like 1x (game 60, in-between
    pictures 95 vs 96/s over 105-590 s, interpolation check as near-exact as at 1x: median 0.003% of pixels off by a
    level or two), GPU 20-60 W. Replay GPU time is about the same at 1x and 3x (~2 ms; draw overhead, not pixels).
    Run 278 (3x) missed ~0.7 refreshes/s in the field where 279 (1x) missed 0.004/s; run 280 (4x) then missed none
    there and 281 (3x + 16:9) 0.026/s (one every ~40 s, the window loop's own time, not a GPU wait), so 278's
    misses were most likely other load on the PC at the time (not traced: the trace came later); the early opening
    (title, movie) misses a few at every scale (there the window waits 5-9 ms on the GPU). `PS2X_PRESENT_TRACE=1` (RAIDOU-DEBUG) prints, per missed refresh,
    where the window loop's time went. `PLAY_RAIDOU.bat` sets `auto` (`set PS2X_RES_SCALE=1` first for 1x).
- **Launcher (2026-11-29, `RaidouLauncher.exe`, source `launcher/`):** one window instead of the bats (the 16:9 bat is
  gone; `PLAY_RAIDOU.bat` stays as the plain default start). Win32 + GDI+, static CRT, per-monitor-v2 DPI, frameless
  ink / gold / crimson look; the crest is original (`tools/make_launcher_icon.py` draws `launcher/raidou.ico`).
  Pages: Play (summary of the choices, saves / logs), Display (4:3 / 16:9 / 16:9 cropped to narrow paintings,
  resolution Auto or 1-6x, window size filtered by the main monitor's work area, start fullscreen, smooth motion,
  sharp pixels), Sound (volume, mute), Controls (the real map, see below), Advanced (renderer, close or keep the
  launcher, desktop shortcut to `--play`, reset). Settings in `launcher.ini` (git-ignored). Every variable it owns is
  set or removed on each start (`PS2X_MC_ROOT`, `_GS`, `_INTERP`, `_RES_SCALE`, `_WIDESCREEN(_FIT)`, `_WINDOW`,
  `_FULLSCREEN`, `_FILTER`, `_AUDIO_MUTE`, `_VOLUME`); others pass through. Starts ps2EntryRunner exactly like the
  bat (cwd `run\`, logs `play_out/err.txt`, the previous run kept as `*_prev.txt`), no console window, waits for it:
  a non-zero exit shows a crash report with the log's end. Single instance per folder; a start lock against two
  `--play`s. Paths the runtime can't read through its narrow `main` / `getenv` (outside the ANSI code page) go as
  8.3 short names. Missing `game\SLUS_214.31`: "Extract from my disc image..." runs `tools\extract_iso.py` (py -3 /
  python) into `game\.extracting`, moved into `game\` with SLUS_214.31 last when it succeeds.
  - Runtime additions for it: `PS2X_FULLSCREEN=1` (borderless fullscreen at start = F11, before the presenter reads
    the refresh), `PS2X_VOLUME=0..100` (raylib master volume), and `SetExitKey(KEY_NULL)`: Esc used to close the game
    at once (raylib's default exit key) although ps2_pad.cpp maps it to Circle; now Esc is Circle, Alt+F4 / the close
    button quit.
  - Real key map = ps2_pad.cpp's `PSPadBackend` (Pad.cpp's `applyKeyboardState` is dead: the backend never returns
    false): arrows or WASD = D-pad, X/Space = Cross, C/Esc = Circle, Z/Numpad 0 = Square, V/Numpad 1 = Triangle, Q/E
    = L1/R1, Left/Right Shift = L2/R2, Enter = Start, Tab = Select; no sticks or L3/R3 on the keyboard, and the
    keyboard is not read while a pad is connected. README and PLAY_RAIDOU.bat had an older map (fixed).
  - Test hooks: `--screenshot <dir> [--dpi N]` (renders every page and state to PNG + a layout report, can't start
    anything, writes no ini), `--root <dir>`, `--test-profile` (run\launcher_test.ini, run\mc0_test,
    logs\launcher_test_*.txt, always muted) with `--quit-after <s> [--quit-code n]`. Built by two agents, reviewed by
    four (Win32, parity with the bat and runtime, what a player sees, the runtime switches), 25 of 26 findings
    confirmed by a second agent and fixed. Checked here: a test-profile start (16:9, 3x, 1600x900, volume 40: the
    runtime log shows each), fullscreen start + F11 back to a 1280x960 window, the live window; the player's saves,
    logs and ini untouched. Not checked: a real ISO extraction, the crash dialog, the desktop shortcut.
- **One-click setup (2026-11-29, `SETUP.bat` + `setup/`):** drag the disc image onto SETUP.bat (or double-click: an
  .iso next to the folder, a file dialog, a mounted image / the disc's own files); it does every manual step:
  checks the disc (SYSTEM.CNF -> SLUS_214.31, ELF size + CRC32 58ECD41E) and extracts it (game\.extracting, ELF moved
  last), fetches PS2Recomp at e563698 + applies patches/0001 (records the applied patch; after an update it swaps
  old patch -> new in a private git index; any other local change stops it), builds ps2_recomp, recompiles
  (compare-and-replace: unchanged files keep their links and dates), syncs the runner, makes the VU1 code offline,
  builds ps2EntryRunner and the launcher, offers a desktop shortcut and starts the launcher. Every step skips when
  done (stamps with the patch + pin), `SETUP.bat --check` reports without changing anything, logs\setup.log keeps
  everything, one setup at a time (logs\setup.lock). Modelled on the Gauntlet setup.
  - Compiler: clang-cl + lld-link (installed LLVM >= 20 and new enough for the STL it pairs with, else a portable
    LLVM) with Visual Studio's SDK / CRT when installed, else Microsoft's CRT + SDK fetched by xwin (the person
    accepts Microsoft's license); Ninja Multi-Config, static CRT. Existing Visual Studio build folders (this dev
    tree) are reused as they are. clang-cl needed `-msse4.1` for the runtime (MSVC allows SSE4.1 intrinsics without
    it): ps2xRuntime/CMakeLists.txt, clang only. Portable Python + MinGit when missing.
  - Offline VU1 code: the game's one VU1 image (hash 5b052fb121990f94) is in the ELF: 8 VIF MPG blocks at file offset
    0x2AA494 (1,884 pairs). `ps2_vu1_emit <ELF> config/vu1c_entries_5b052fb121990f94.txt <dir>` (new target
    ps2xVu1Emit, ps2xRuntime/src/tools/ps2_vu1_emit.cpp, links only the runtime library) finds the chain whose
    image has that hash and runs the same generator as PS2X_VU1_EMIT: its 10 files are byte-identical to the ones
    from the in-game emit, so no game run is needed. The entries list (47 program entries / JR targets) is in config/.
  - Tested: a fresh 37-file copy on this PC (installed Python / Git / LLVM 23 + VS 18 SDK): disc -> booting game in
    3:48 (ps2_recomp build 1:11, recompile 0:27, VU1 0:44, game 1:05 with 12 jobs), a second run skips all in 5 s,
    recompiled + VU1 output identical to the dev tree's, the built game boots (GPU, 4x auto, compiled VU1). Reviewed
    by four agents (data safety, other PCs, build parity, wording): 21 confirmed findings fixed (configure that
    failed half-way, interrupted .venv, network shares, LLVM < 20 vs the VS 2026 STL, OEM code page in vcvars, mounted
    images / physical disc, OneDrive, Smart App Control up front, the license prompt, two setups at once).
  - Clean Windows (Windows Sandbox, no Python / Git / VS / LLVM; scratch\raidou_sandbox, VPN off: ExpressVPN blocks
    the sandbox's network): portable Python + MinGit + LLVM 23 + xwin CRT/SDK, disc -> game + launcher + 10 VU1 files
    in 16.8 min (ps2_recomp 3:02, recompile 1:25, VU1 3:47, game 7:53 at 8 jobs), second run builds nothing. It
    found three bugs, fixed: fetch.ps1 gave up after ~15 s while a network was still coming up (now 5 tries over
    about a minute, "seems offline" message); git refused a repo folder owned by another account ("not in a git
    directory": an external drive, a sandbox mapping) -> safe.directory=* for the setup's own git processes; the
    xwin toolchain lost its compiler path in CheckIPOSupported's project-mode try_compile -> handed on through the
    environment.

- **Toward playable (2026-11-25):**
  - **Name entry flickered** between the menu and its light-ray background. The host window thread latched the
    displayed frame whenever it saw a new vblank, at an arbitrary point in the EE's next frame; with the GS thread a
    frame behind, that wasn't what the vblank showed. Now `GS::asyncVsync` (called at the EE's vblank) queues a
    present-latch entry carrying that vblank's display registers; the GS thread latches the frame when it reaches
    it, in order with the drawing (inline GS: latched directly at the vblank). `PS2X_VBLANK_LATCH=0`: old way.
  - Also off by default now: upstream's "preferred display source" heuristic (show a full-screen blend-copy's
    source texture instead of DISPFB; `PS2X_GS_PREFERRED_SOURCE=1`), which made one swap buffer show only the
    light rays.
  - **Vblank debt:** each vblank was due at the previous due time + 16.7 ms, so after slow 3D the game ran fast
    (up to ~79 vblanks/s, then ~62 for minutes) to catch up. At most one period of debt is kept now.
  - **Saves:** `PS2X_MC_ROOT` sets the memory card folder (default `game\mc0`). `PLAY_RAIDOU.bat` uses
    `saves\mc0`; `tools\test_run.ps1` uses `run\mc0_test`.
  - Name entry: X types, Start moves First -> Last, Start again = Done, then "Is this okay?" defaults to No (Up, X).
  - **Black screen after the name entry (fixed):** the DMA chain walker stopped after 4096 tags. The next event's
    VIF1 chain is longer (815 KB), so CHCR showed a REF tag instead of END, and the game (render thread 0x35BED0)
    took its "chain stopped on a tag interrupt" path: restart the channel, then spin on CSR FINISH forever (6 M CSR
    reads/s, the game logic thread starved). Cap now 1M tags. Found with `PS2X_PROFILE=1` (`[csr]`, `[ee-threads]`),
    `PS2X_SAMPLE=1` and `[dma-chain]` logs (VIF1 chains that stop before END). The game now reaches the Kuzunoha
    Training Hall with player control (field ~32 vblanks/s).
  - Walking (left stick) and the first battle (Undead Zombies, sword / gun / guard tutorial) work; battles run at
    ~42 vblanks/s. The memory card is seen (LOAD GAME: "save data was not found on memory card (8MB) ... slot 1").
  - Window: 1280x960, 4:3 picture, bilinear scaling (`PS2X_FILTER=nearest`), F11 borderless fullscreen.
  - **In-game music missing (open):** music is streamed by the IOP driver SDFSDMAN ("sdf_sound_driver": MODMIDI /
    MODHSYN / MODMSIN, a 240 Hz hard timer at fn 0x619A0 - that timer runs). Tracks are `/soundat3/*.at3`, read by
    the EE with the sceCdSt API. The title track (op_title.at3) plays: core0 voices 0/1 (SSA 0xF0000 / 0xF0180,
    pitch 0x1000, hard-panned) loop two ~28 ms ADPCM rings that the driver refills with 0x100-byte DMAs, paced by
    IRQA moving through the ring. After the title no later track (ayashii.at3, battle01.at3) ever starts: no ring
    DMAs, no stream voices, IRQA parked at 0xF0080 - the driver looks idle, so the play request (EE SIF cmd 0,
    0x30 bytes, right after the first 0x8000-byte read) or the IOP-side file read for the new track is the place to
    look next. Sound effects play. Done meanwhile: SPU2 voices keep fetching after key-off / one-shot ends (as the
    hardware does; IRQA hits from silent voices), and `PS2X_IOP_REALTIME=1` (opt-in) keeps IOP time from falling
    behind real time while 3D runs below 60 (the ~28 ms rings would starve). Debug: `[spu2-voices]` now shows irqa
    and each voice's block peak, `[iop-timer]` hard timer calls per 5 s, `PS2X_DUMP_LOAD=<name>` (override hook; it
    did not catch the .at3 data, the hooked call is only the request).
    - The EE -> IOP sound commands (SIF user cmd 0; `[sceSifSendCmd] ... data` logs the first 400 with payload):
      byte 3 of word 0 = size (0x20/0x30) | group, byte 2 = opcode, word 1 = sequence number. Seen: `30 A0` load MIDI
      `/sound/MIDInnnn.SMG`; `30 20 0159.. 7F` play MIDI 0x159 (the opening event's music is MIDI: a sustained
      detuned voice pair on core0 v22/v23 at 0x4E800 - probably right, just quiet); `22 50 0159` stop MIDI;
      `20 90 id .. vol` play a sound effect; `21 2F` start stream 0x2F (title, plays), `21 00` stop stream;
      `21 B0 011CBC00 .. 3F007F` start stream 0xB0 at battle start (battle01.at3) - this one never plays. The
      IOP side (SDFSDMAN) uses sifcmd SendCmd/CallRpc and sdfiopfl (EE file-read RPC), not sceSifGetOtherData.
      Next: trace SDFSDMAN's handler for `21 xx` (irxdis in the scratchpad) and compare the title vs battle paths.
    - But SDFSDMAN imports no libsd transfer call (libsd 4,5,7,8,9,11,17,19,23,27 only; its SIF handler at module
      +0x3F64 just queues the 128-byte packet and signals a worker). The 0x100-byte ring DMAs (IOP buffer
      0x184D80) therefore come from the EE driving libsd through SDRDRV (sceSdRemote): the stream is fed by EE game
      code reading the .at3 with sceCdSt. So the battle/event stream most likely stalls on the EE side (the
      streaming code after the first 0x8000-byte read) - look there first.
    - The feeder is **EE thread 6** (every .at3 read: thread=6, ra=0x0036D5B4; the load log now prints both). In
      battle it gets ~1% / 8-30 dispatches/s, then 0 (render thread 3 takes ~89%: VU1 runs inside it). With
      `PS2X_IOP_REALTIME=1` thread 6 keeps ~1% but the battle stream still doesn't start (only the old title
      voices, silent, IRQA still 0xF0080) - so not only starvation. Next: break on thread 6 after its first read
      (what it waits for: an IOP reply, a semaphore, the sceCdSt buffer?) and compare with the title run.

## What's missing to be playable (next steps)

**State 2026-11-25 (f3cf10a): playable from NEW GAME through the opening, name entry and into the Kuzunoha Training
Hall tutorial battle** (`PLAY_RAIDOU.bat`). Open items, most important first:

- **In-game music:** works (title, event and battle tracks, MIDI, sound effects) since 2026-11-27; see "Event
  music + MMI recompiler fix" above. Unknown: what EE sound command `21 B0` (sent at battle start) is for.
- **Speed:** with the VU1 compiler (see "VU1 compiler" above) the Training Hall field and the tutorial battle run at
  a steady 60 vblanks/s. Still below 60: the opening event's fire scene (~31-45 for ~45 s; the early explosion is
  48-60), **GS-bound** (see "GS rasteriser, round 4 / 5"): ~50 M bilinear-filtered, blended, depth-tested pixels/s of
  8/4-bit palette trifans on 4 threads. Next: more band threads (`PS2X_GS_THREADS`, default 3 extra; not raised by
  default because of this PC's power cuts), templated span loops per draw mode, or a GPU GS path.
- Saving untested (the card is seen as formatted and empty; saves go to `saves\mc0`).

Older history of this section:

1. **Opening event: text and 3D now render** (fixed 2026-11-24; X advances the dialogue: "Elderly voice: As the
   sun shines above, it casts shadows ..."). Three bugs:
   - **VF0 per thread:** `R5900Context()` zeroed VU0 VF0, and only the main context set it to (0,0,0,1). Game
     threads (the camera code runs on EE thread 9) computed `vmulax.w ACC, vf0, ...` / `vrsqrt Q, vf0w, ...` with
     0, so the look-at (0x364D88) and every view matrix (0x3B2E60...) came out zero, collapsing every 3D vertex and
     text glyph to the screen centre with STQ = FLT_MAX. VF0 is now set in the constructor.
   - **sceGsExecLoadImage DBP units:** the HLE scaled libgraph's DBP (already in 256-byte blocks) by 8, so the font
     sheet (0x3D52) and its palettes (0x3F52...) went elsewhere; the font palette read back as zeros. Also for
     sceGsExecStoreImage's SBP.
   - **Reversed sprites:** glyph sprites come with the first vertex bottom-right. DrawSprite normalised the
     rectangle but not the texture coordinates, so every glyph was flipped; U/V now swap with X/Y.
   How it was found: `PS2X_PRIMDUMP=1` (primitive dumps, palette/texture images `primtex_*.ppm`, and capture of the
   next VU1 runs `vu1cap_*` with VU memory before/after when a collapsed triangle appears), `[vif1] MSCAL` entry /
   ITOP counts, `[gs-xfer]` / `[gs-clut]` / `[gs-watch]` / `[gs-loadimage]` logs, and an EE RAM dump.
   **Still to look at:** a garbled strip along the bottom of the dialogue box; the 3D scenes run at ~12 vblanks/s
   (VU1 interpreter ~90%).
2. **Speed: now full speed in the title movie and menu** (60 vblanks/s, the movie at its 30 pictures/s, the EE idle
   ~20%, movie audio gap-free). How it got there, measured with the RAIDOU-DEBUG `[vblank-rate]` / `[prof]` /
   `[ipu-prof]` lines (stderr, every 5 s / 2 s; `PS2X_PROFILE=1` adds `[ee-threads]`, `[ee-entries]` and
   `[gs-modes]`, which cost time):
   - Vblanks fire when the EE has executed 1/60 s of cycles *and* that real time has passed, so the game ran at the
     host's EE speed: ~30 vblanks/s, the movie at 15 pictures/s and its audio stream running dry.
   - **The biggest cost was logging.** PS2Recomp's `PS2X_ENABLE_AGRESSIVE_LOGS` defaults to ON; every SIF DMA
     (`sceSifSetDma`, ~100/s for movie audio) wrote two lines to unbuffered `std::cerr` in ~30 small writes, about
     3 ms per call: 31% of wall time. **Configure with `-DPS2X_ENABLE_AGRESSIVE_LOGS=OFF`** (build/runtime has it).
   - Software GS: large sprites/triangles are split into row bands over a small worker pool (`PS2X_GS_THREADS`,
     default 3, sleeping workers; draws whose texture overlaps their target stay single-threaded), and a fast pixel
     pipeline handles CT32/CT24 frames, Z32/Z24 depth and CT32/CT24/T8 textures with per-primitive state and
     inline swizzled addressing (`PS2X_GS_FAST=0` turns it off). `PS2X_GS_VERIFY=1` draws every primitive both
     ways and compares VRAM: 50,000 primitives through boot, movie and title menu, zero differences.
   - Options kept: `PS2X_HOST_PACED=1` (timed events on host time; worse while drawing was slow, off by default) and
     idle-loop skipping for lone lowest-priority threads (`PS2X_IDLE_SKIP=0` off; it rarely triggers here because
     the main thread's wait loop blocks and changes other threads' priorities on every pass).
3. **Performance:** software GS + VU1 interpreter; a GPU GS path later. Reverb for the SPU2 mix.
4. **Clean-up:** the `RAIDOU-DEBUG` logging in the patch and override (rate-limited).
