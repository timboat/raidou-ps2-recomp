// Checks the R5900 MMI helpers (deps/PS2Recomp/ps2xRuntime/include/ps2_mmi.h) against hand-worked examples from the
// EE Core Instruction Set Manual's definitions, and the runtime's saturating / funnel-shift macros against scalar
// references on random inputs. Build: see build.bat next to this file.
#include "ps2_mmi.h"

#include <cstdio>
#include <random>

static int g_fail = 0;
static void check(const char *name, __m128i got, const ps2mmi::V &want)
{
    const ps2mmi::V g = ps2mmi::load(got);
    for (int i = 0; i < 4; ++i)
    {
        if (g.w[i] != want.w[i])
        {
            std::printf("FAIL %s: word %d = %08X, want %08X\n", name, i, g.w[i], want.w[i]);
            ++g_fail;
            return;
        }
    }
    std::printf("ok   %s\n", name);
}
static ps2mmi::V W(uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3)
{
    ps2mmi::V v;
    v.w[0] = w0;
    v.w[1] = w1;
    v.w[2] = w2;
    v.w[3] = w3;
    return v;
}
static ps2mmi::V H(int16_t h0, int16_t h1, int16_t h2, int16_t h3, int16_t h4, int16_t h5, int16_t h6, int16_t h7)
{
    ps2mmi::V v;
    const int16_t h[8] = {h0, h1, h2, h3, h4, h5, h6, h7};
    for (int i = 0; i < 8; ++i)
        v.sh[i] = h[i];
    return v;
}
static __m128i X(const ps2mmi::V &v) { return ps2mmi::store(v); }

// Scalar references for the existing runtime macros.
static int32_t satAdd(int32_t a, int32_t b)
{
    const int64_t s = static_cast<int64_t>(a) + b;
    return s > INT32_MAX ? INT32_MAX : (s < INT32_MIN ? INT32_MIN : static_cast<int32_t>(s));
}
static int32_t satSub(int32_t a, int32_t b)
{
    const int64_t s = static_cast<int64_t>(a) - b;
    return s > INT32_MAX ? INT32_MAX : (s < INT32_MIN ? INT32_MIN : static_cast<int32_t>(s));
}

#include "ps2_runtime_macros_mmi_subset.h"

int main()
{
    using namespace ps2mmi;
    // rs halfwords 1..8, rt halfwords 10, 20, ..., 80 (h3 / h7 negative): products 10, 40, 90, -160, 250, 360, 490, -640.
    const V rs = H(1, 2, 3, 4, 5, 6, 7, 8), rt = H(10, 20, 30, -40, 50, 60, 70, -80);
    {
        __m128i lo = X(W(0, 0, 0, 0)), hi = X(W(0, 0, 0, 0));
        const __m128i rd = pmulth(X(rs), X(rt), lo, hi);
        // LO.w0 = p0, LO.w1 = p1, HI.w0 = p2, HI.w1 = p3, LO.w2 = p4, LO.w3 = p5, HI.w2 = p6, HI.w3 = p7
        check("PMULTH LO", lo, W(10, 40, 250, 360));
        check("PMULTH HI", hi, W(90, static_cast<uint32_t>(-160), 490, static_cast<uint32_t>(-640)));
        check("PMULTH rd", rd, W(10, 90, 250, 490));
        const __m128i rd2 = pmaddh(X(rs), X(rt), lo, hi); // accumulate once more: doubles
        check("PMADDH LO", lo, W(20, 80, 500, 720));
        check("PMADDH HI", hi, W(180, static_cast<uint32_t>(-320), 980, static_cast<uint32_t>(-1280)));
        check("PMADDH rd", rd2, W(20, 180, 500, 980));
        pmsubh(X(rs), X(rt), lo, hi);
        check("PMSUBH LO", lo, W(10, 40, 250, 360));
        check("PMFHL.LW", pmfhl(0, lo, hi), W(10, 90, 250, 490));
        check("PMFHL.UW", pmfhl(1, lo, hi), W(40, static_cast<uint32_t>(-160), 360, static_cast<uint32_t>(-640)));
        check("PMFHL.SH", pmfhl(4, lo, hi), H(10, 40, 90, -160, 250, 360, 490, -640));
        check("PMFHL.LH", pmfhl(3, lo, hi), H(10, 40, 90, -160, 250, 360, 490, -640));
    }
    {
        __m128i lo = X(W(0x11, 0x22, 0x33, 0x44)), hi = X(W(0x55, 0x66, 0x77, 0x88));
        const __m128i rd = phmadh(X(rs), X(rt), lo, hi);
        // LO.w0 = p1 + p0 = 50, HI.w0 = p3 + p2 = -70, LO.w2 = p5 + p4 = 610, HI.w2 = p7 + p6 = -150; odd words stay.
        check("PHMADH LO", lo, W(50, 0x22, 610, 0x44));
        check("PHMADH HI", hi, W(static_cast<uint32_t>(-70), 0x66, static_cast<uint32_t>(-150), 0x88));
        check("PHMADH rd", rd, W(50, static_cast<uint32_t>(-70), 610, static_cast<uint32_t>(-150)));
        phmsbh(X(rs), X(rt), lo, hi); // odd - even: 30, -250, 110, -1130
        check("PHMSBH LO", lo, W(30, 0x22, 110, 0x44));
        check("PHMSBH HI", hi, W(static_cast<uint32_t>(-250), 0x66, static_cast<uint32_t>(-1130), 0x88));
    }
    {
        // PMFHL.SH / .SLW saturation
        const __m128i lo = X(W(40000, static_cast<uint32_t>(-40000), 5, 0x80000000u)), hi = X(W(1, 0xFFFFFFFFu, 0, 0xFFFFFFFFu));
        check("PMFHL.SH sat", pmfhl(4, lo, hi), H(32767, -32768, 1, -1, 5, -32768, 0, -1));
        // SLW: {HI.w0:LO.w0} = 0x1_00009C40 -> 0x7FFFFFFF; {HI.w2:LO.w2} = 5 -> 5
        check("PMFHL.SLW", pmfhl(2, lo, hi), W(0x7FFFFFFFu, 0, 5, 0));
    }
    {
        // PMULTW / PMADDW: words 0 and 2; LO.dw = sext(low 32), HI.dw = sext(high 32), rd.dw = product
        __m128i lo = X(W(0, 0, 0, 0)), hi = X(W(0, 0, 0, 0));
        const __m128i rd = pmultw(X(W(0x10000, 7, static_cast<uint32_t>(-3), 9)), X(W(0x30000, 8, 5, 10)), lo, hi);
        check("PMULTW rd", rd, W(0, 3, static_cast<uint32_t>(-15), 0xFFFFFFFFu));
        check("PMULTW LO", lo, W(0, 0, static_cast<uint32_t>(-15), 0xFFFFFFFFu));
        check("PMULTW HI", hi, W(3, 0, 0xFFFFFFFFu, 0xFFFFFFFFu));
        pmaddw(X(W(2, 0, 2, 0)), X(W(3, 0, 3, 0)), lo, hi);
        check("PMADDW LO", lo, W(6, 0, static_cast<uint32_t>(-9), 0xFFFFFFFFu));
        check("PMADDW HI", hi, W(3, 0, 0xFFFFFFFFu, 0xFFFFFFFFu));
        pmultuw(X(W(0xFFFFFFFFu, 0, 2, 0)), X(W(2, 0, 3, 0)), lo, hi);
        check("PMULTUW LO", lo, W(0xFFFFFFFEu, 0xFFFFFFFFu, 6, 0));
        check("PMULTUW HI", hi, W(1, 0, 0, 0));
    }
    {
        __m128i lo = X(W(0, 0, 0, 0)), hi = X(W(0, 0, 0, 0));
        pdivw(X(W(static_cast<uint32_t>(-7), 0, 100, 0)), X(W(2, 0, 7, 0)), lo, hi, false);
        check("PDIVW LO", lo, W(static_cast<uint32_t>(-3), 0xFFFFFFFFu, 14, 0));
        check("PDIVW HI", hi, W(0xFFFFFFFFu, 0xFFFFFFFFu, 2, 0));
        pdivbw(X(W(100, static_cast<uint32_t>(-100), 7, 9)), X(H(-7, 0, 0, 0, 0, 0, 0, 0)), lo, hi);
        check("PDIVBW LO", lo, W(static_cast<uint32_t>(-14), 14, static_cast<uint32_t>(-1), static_cast<uint32_t>(-1)));
        check("PDIVBW HI", hi, W(2, static_cast<uint32_t>(-2), 0, 2));
        pmthl_lw(X(W(1, 2, 3, 4)), lo, hi);
        check("PMTHL.LW LO", lo, W(1, 14, 3, static_cast<uint32_t>(-1)));
        check("PMTHL.LW HI", hi, W(2, static_cast<uint32_t>(-2), 4, 2));
    }
    {
        const V t = H(0, 1, 2, 3, 4, 5, 6, 7), u = W(0xA, 0xB, 0xC, 0xD);
        check("PEXEH", pexeh(X(t)), H(2, 1, 0, 3, 6, 5, 4, 7));
        check("PEXCH", pexch(X(t)), H(0, 2, 1, 3, 4, 6, 5, 7));
        check("PREVH", prevh(X(t)), H(3, 2, 1, 0, 7, 6, 5, 4));
        check("PEXEW", pexew(X(u)), W(0xC, 0xB, 0xA, 0xD));
        check("PEXCW", pexcw(X(u)), W(0xA, 0xC, 0xB, 0xD));
        check("PROT3W", prot3w(X(u)), W(0xB, 0xC, 0xA, 0xD));
        const V s8 = H(10, 11, 12, 13, 14, 15, 16, 17);
        check("PINTH", pinth(X(s8), X(t)), H(0, 14, 1, 15, 2, 16, 3, 17));
        check("PINTEH", pinteh(X(s8), X(t)), H(0, 10, 2, 12, 4, 14, 6, 16));
        check("PABSW", pabsw(X(W(0x80000000u, static_cast<uint32_t>(-5), 5, 0))), W(0x7FFFFFFFu, 5, 5, 0));
        check("PABSH", pabsh(X(H(-32768, -5, 5, 0, 1, -1, 32767, -32767))), H(32767, 5, 5, 0, 1, 1, 32767, 32767));
        // PSLLVW rd, rt, rs: rt words 0/2 shifted by rs words 0/2, sign-extended
        check("PSLLVW", pshiftvw(X(W(4, 99, 31, 99)), X(W(0x08000001u, 0, 1, 0)), 0), W(0x80000010u, 0xFFFFFFFFu, 0x80000000u, 0xFFFFFFFFu));
        check("PSRLVW", pshiftvw(X(W(4, 0, 0, 0)), X(W(0x80000000u, 0, 0x80000000u, 0)), 1), W(0x08000000u, 0, 0x80000000u, 0xFFFFFFFFu));
        check("PSRAVW", pshiftvw(X(W(4, 0, 36, 0)), X(W(0x80000000u, 0, 0x80000000u, 0)), 2), W(0xF8000000u, 0xFFFFFFFFu, 0xF8000000u, 0xFFFFFFFFu));
    }
    // Existing runtime macros against scalar references on random inputs.
    std::mt19937 rng(7);
    int bad = 0;
    for (int n = 0; n < 200000 && bad < 5; ++n)
    {
        V a, b;
        for (int i = 0; i < 4; ++i)
        {
            const uint32_t pick = rng() % 4;
            a.w[i] = pick == 0 ? 0x7FFFFFF0u + (rng() & 31) : (pick == 1 ? 0x80000000u + (rng() & 31) : rng());
            b.w[i] = (rng() & 1) ? rng() : (rng() & 63);
        }
        const V add = load(subset::paddsw(X(a), X(b))), sub = load(subset::psubsw(X(a), X(b)));
        const uint32_t sa = (rng() % 16) * 8;
        const V q = load(subset::qfsrv(X(a), X(b), sa));
        // QFSRV: (rs:rt) >> sa bits, low 128 (rs is the upper half)
        V want;
        for (int i = 0; i < 16; ++i)
        {
            const uint32_t src = i + sa / 8;
            want.b[i] = src < 16 ? b.b[src] : a.b[src - 16];
        }
        for (int i = 0; i < 4; ++i)
        {
            if (static_cast<int32_t>(add.w[i]) != satAdd(a.sw[i], b.sw[i]) || static_cast<int32_t>(sub.w[i]) != satSub(a.sw[i], b.sw[i]))
            {
                std::printf("FAIL PADDSW/PSUBSW %08X %08X -> %08X %08X\n", a.w[i], b.w[i], add.w[i], sub.w[i]);
                ++bad;
            }
            if (q.w[i] != want.w[i])
            {
                std::printf("FAIL QFSRV sa=%u word %d %08X want %08X\n", sa, i, q.w[i], want.w[i]);
                ++bad;
                break;
            }
        }
    }
    g_fail += bad;
    std::printf(bad ? "FAIL random macro checks\n" : "ok   PADDSW / PSUBSW / QFSRV (200k random)\n");
    std::printf("%s: %d failures\n", g_fail ? "FAILED" : "PASSED", g_fail);
    return g_fail ? 1 : 0;
}
