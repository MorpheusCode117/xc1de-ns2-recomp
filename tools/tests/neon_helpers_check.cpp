// Bit-exact check of the packed-SSE NEON helpers and the FRSQRTE table in recomp/include/nxrecomp against the element-by-element
// reference code of the same headers (v_*_ref, recip_sqrt_estimate_loop), on random and special inputs. No game, no runtime.
// With -DNXH_NO_REF (the headers have no *_ref functions: the pinned nxrecomp set) it checks nothing and prints "digest <hex> <cases>":
// the same program built against two header sets gives the same digest iff the helpers return the same bytes.
// Build: <c++> -std=c++20 -O1 [-mfma] -I<recomp/include> neon_helpers_check.cpp (tools/tests/test_helper_headers.py does it).
// Prints "ok <cases>" and exits 0, or the first mismatches and exits 1.
#include <nxrecomp/ctx.h>
#include <cstdio>
#include <cstdlib>

static uint64_t rng_state = 0x9e3779b97f4a7c15ull;
static uint64_t rnd() {
    rng_state ^= rng_state << 13; rng_state ^= rng_state >> 7; rng_state ^= rng_state << 17;
    return rng_state;
}
static uint32_t lane() {
    static const uint32_t special[] = {
        0x00000000u, 0x80000000u, 0x3f800000u, 0xbf800000u, 0x7f800000u, 0xff800000u, 0x7fc00000u, 0xffc00000u, 0x7f800001u, 0xff800001u,
        0x00000001u, 0x007fffffu, 0x80000001u, 0x807fffffu, 0x00800000u, 0x01000000u, 0x7f7fffffu, 0xff7fffffu, 0x40000000u, 0x3f000000u,
        0x3fc00000u, 0x7fffffffu, 0x7f000000u, 0x00ffffffu, 0x7e800000u, 0x7e7fffffu,
    };
    const uint64_t k = rnd();
    switch (k % 8) {
    case 0: case 1: case 2: return special[(k >> 8) % (sizeof(special) / sizeof(special[0]))];
    case 3: return (uint32_t)(rnd());                                   // any bits, NaNs and denormals included
    default: {                                                          // ordinary magnitudes, both signs
        const uint32_t e = 100 + (uint32_t)((k >> 8) % 55);             // exponent 2^-27 .. 2^27
        return ((uint32_t)(k >> 40) & 0x80000000u) | (e << 23) | ((uint32_t)rnd() & 0x7fffffu);
    }
    }
}
static V128 vec() { V128 v; for (int i = 0; i < 4; i++) v.w[i] = lane(); return v; }

static long cases = 0, bad = 0;
static uint64_t digest = 14695981039346656037ull;                       // FNV-1a over every result of the helpers under test
static void mix(const V128 &v) { for (int i = 0; i < 16; i++) digest = (digest ^ ((const uint8_t *)&v)[i]) * 1099511628211ull; }
#ifdef NXH_NO_REF                                                       // a header set without the *_ref functions: only the digest
#define CHECK(call, refcall, what, a1, a2, a3) do { call; mix(f); cases++; } while (0)
#else
#define CHECK(call, refcall, what, a1, a2, a3) do { call; refcall; mix(f); cases++; if (memcmp(&f, &r, 16)) report(what, a1, a2, a3, a, b, acc, f, r); } while (0)
#endif
static void report(const char *what, int a, int b, int c, const V128 &x, const V128 &y, const V128 &r, const V128 &fast, const V128 &ref) {
    if (bad++ >= 12) return;
    printf("MISMATCH %s (%d %d %d): a=%08x %08x %08x %08x b=%08x %08x %08x %08x acc=%08x %08x %08x %08x\n  fast=%08x %08x %08x %08x\n  ref =%08x %08x %08x %08x\n",
           what, a, b, c, x.w[0], x.w[1], x.w[2], x.w[3], y.w[0], y.w[1], y.w[2], y.w[3], r.w[0], r.w[1], r.w[2], r.w[3],
           fast.w[0], fast.w[1], fast.w[2], fast.w[3], ref.w[0], ref.w[1], ref.w[2], ref.w[3]);
}

int main(int argc, char **argv) {
    const long iters = argc > 1 ? atol(argv[1]) : 20000;
    // FRSQRTE: the table against the loop it was made from, for every input the table covers.
    for (uint32_t a = 128; a < 512; a++) {
        const uint32_t t = recip_sqrt_estimate(a);
        digest = (digest ^ t) * 1099511628211ull; cases++;
#ifndef NXH_NO_REF
        if (t != recip_sqrt_estimate_loop(a)) { printf("MISMATCH rsqrt table %u: %u vs %u\n", a, t, recip_sqrt_estimate_loop(a)); bad++; }
#endif
    }
    for (long it = 0; it < iters; it++) {
        const V128 a = vec(), b = vec(), acc = vec();
        V128 f, r; (void)r;
        for (int n = 1; n <= 4; n *= 2) {
            for (int op = F_ADD; op <= F_ADDP; op++) {
                f = acc; r = acc;
                CHECK(v_f3v(&f, &a, &b, op, 0, n), v_f3v_ref(&r, &a, &b, op, 0, n), "v_f3v", op, n, 0);
                for (int idx = 0; idx < 4; idx += 3) {
                    f = acc; r = acc;
                    CHECK(v_f3e(&f, &a, &b, idx, op, 0, n), v_f3e_ref(&r, &a, &b, idx, op, 0, n), "v_f3e", op, n, idx);
                }
            }
            for (int op = F1_ABS; op <= F1_CMLE0; op++) {
                f = acc; r = acc;
                CHECK(v_f1v(&f, &a, op, 0, n), v_f1v_ref(&r, &a, op, 0, n), "v_f1v", op, n, 0);
            }
        }
        const uint64_t val = rnd();
        for (int sz = 0; sz < 4; sz++)
            for (int n = 1; n <= 16; n *= 2) {
                if ((n << sz) > 16) continue;
                f = acc; r = acc;
                CHECK(v_dup(&f, val, sz, n), v_dup_ref(&r, val, sz, n), "v_dup", sz, n, 0);
            }
        for (int q = 0; q < 2; q++) {
#define EXT(k) if (q || k < 8) { f = acc; r = acc; CHECK(v_ext(&f, &a, &b, k, q), v_ext_ref(&r, &a, &b, k, q), "v_ext", k, q, 0); }
            EXT(0) EXT(1) EXT(2) EXT(3) EXT(4) EXT(5) EXT(6) EXT(7) EXT(8) EXT(9) EXT(10) EXT(11) EXT(12) EXT(13) EXT(14) EXT(15)
        }
    }
    if (bad) { printf("%ld mismatches in %ld cases\n", bad, cases); return 1; }
#ifdef NXH_NO_REF
    printf("digest %016llx %ld\n", (unsigned long long)digest, cases);
#else
    printf("ok %ld digest %016llx\n", cases, (unsigned long long)digest);
#endif
    return 0;
}
