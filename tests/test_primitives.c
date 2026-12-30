/*
 * Primitive-level tests for rsa-asm64.
 *
 * Links against the assembly routines (all objects except main.asm) and checks
 * them against independent C reference implementations plus fixed edge cases.
 * Deterministic: xorshift64* PRNG with a fixed seed.
 *
 * Build/run: `make test` (or `make tests/primitives_test && ./tests/primitives_test`).
 *
 * The C side uses __uint128_t/__int128 for the reference arithmetic, so these
 * tests only build with a compiler that provides them (GCC/Clang on x86-64,
 * which is also what the Makefile requires to link the assembly).
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

typedef uint64_t u64;
typedef __uint128_t u128;
typedef __int128 i128;

/* Assembly routines under test. */
extern u64 mod_mul(u64 a, u64 b, u64 m);
extern u64 modexp(u64 base, u64 exp, u64 m);
extern u64 modinv(u64 a, u64 m);
extern u64 is_prime(u64 candidate);
extern u64 rsa_encrypt(u64 msg, u64 e, u64 n);
extern u64 rsa_decrypt(u64 c, u64 d, u64 n);
extern u64 rsa_keygen(void);

/* Globals shared with rsa_keygen.asm (main.asm, which normally defines them,
 * is deliberately not linked into this test binary). */
u64 p = 61;
u64 q = 53;
u64 e = 17;
u64 n = 0;
u64 d = 0;
u64 phi = 0;

static int checks = 0;
static int failures = 0;

static void check_u64(const char *what, u64 got, u64 want) {
    checks++;
    if (got != want) {
        failures++;
        if (failures <= 40) {
            fprintf(stderr, "FAIL: %s: got %" PRIu64 ", want %" PRIu64 "\n",
                    what, got, want);
        }
    }
}

/* ---- deterministic PRNG ---- */
static u64 rng_state = UINT64_C(0x9e3779b97f4a7c15);

static u64 rng_next(void) {
    u64 x = rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_state = x;
    return x * UINT64_C(0x2545F4914F6CDD1D);
}

/* ---- independent C references ---- */
static u64 ref_mulmod(u64 a, u64 b, u64 m) {
    return (u64)(((u128)a * (u128)b) % (u128)m);
}

static u64 ref_powmod(u64 base, u64 exp, u64 m) {
    u64 result = 1 % m; /* m >= 1 */
    base %= m;
    while (exp != 0) {
        if (exp & 1) {
            result = ref_mulmod(result, base, m);
        }
        exp >>= 1;
        if (exp != 0) {
            base = ref_mulmod(base, base, m);
        }
    }
    return result;
}

static u64 ref_gcd(u64 a, u64 b) {
    while (b != 0) {
        u64 t = a % b;
        a = b;
        b = t;
    }
    return a;
}

static u64 ref_modinv(u64 a, u64 m) {
    i128 old_r = (i128)a, r = (i128)m;
    i128 old_s = 1, s = 0;
    while (r != 0) {
        i128 qq = old_r / r;
        i128 t = old_r - qq * r;
        old_r = r;
        r = t;
        t = old_s - qq * s;
        old_s = s;
        s = t;
    }
    if (old_r != 1) {
        return 0;
    }
    i128 x = old_s % (i128)m;
    if (x < 0) {
        x += (i128)m;
    }
    return (u64)x;
}

/* Same deterministic 12-witness Miller-Rabin as the proven uint64 test set,
 * implemented independently with 128-bit arithmetic. */
static u64 ref_is_prime(u64 cand) {
    static const u64 witnesses[12] = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37};
    if (cand < 2) {
        return 0;
    }
    for (unsigned i = 0; i < 12; i++) {
        u64 w = witnesses[i];
        if (cand == w) {
            return 1;
        }
        if (w > cand || cand % w == 0) {
            return 0;
        }
    }
    u64 odd = cand - 1;
    unsigned twos = 0;
    while ((odd & 1) == 0) {
        odd >>= 1;
        twos++;
    }
    for (unsigned i = 0; i < 12; i++) {
        u64 w = witnesses[i];
        u64 x = ref_powmod(w, odd, cand);
        if (x == 1 || x == cand - 1) {
            continue;
        }
        int passed = 0;
        for (unsigned j = 1; j < twos; j++) {
            x = ref_mulmod(x, x, cand);
            if (x == cand - 1) {
                passed = 1;
                break;
            }
            if (x == 1) {
                break;
            }
        }
        if (!passed) {
            return 0;
        }
    }
    return 1;
}

static u64 random_prime(u64 lo, u64 hi) {
    for (;;) {
        u64 cand = lo + (rng_next() % (hi - lo + 1));
        cand |= 1;
        if (ref_is_prime(cand)) {
            return cand;
        }
    }
}

/* ---- tests ---- */
static void test_mod_mul(void) {
    check_u64("mod_mul(0,0,1)", mod_mul(0, 0, 1), 0);
    check_u64("mod_mul(0,5,7)", mod_mul(0, 5, 7), 0);
    check_u64("mod_mul(1,1,2)", mod_mul(1, 1, 2), 1);
    check_u64("mod_mul(UINT64_MAX-1,UINT64_MAX-1,UINT64_MAX)",
              mod_mul(UINT64_MAX - 1, UINT64_MAX - 1, UINT64_MAX), 1);
    check_u64("mod_mul(2^63,2,2^64-1)",
              mod_mul(UINT64_C(9223372036854775808), 2, UINT64_MAX), 1);
    check_u64("mod_mul(4294967291,4294967291,4294967291)",
              mod_mul(4294967291ULL, 4294967291ULL, 4294967291ULL), 0);

    for (int i = 0; i < 20000; i++) {
        u64 m = rng_next();
        if (m == 0) {
            m = 1;
        }
        u64 a = rng_next() % m;
        u64 b = rng_next() % m;
        u64 got = mod_mul(a, b, m);
        u64 want = ref_mulmod(a, b, m);
        checks++;
        if (got != want) {
            failures++;
            if (failures <= 40) {
                fprintf(stderr,
                        "FAIL: mod_mul(%" PRIu64 ", %" PRIu64 ", %" PRIu64 ") = %" PRIu64
                        ", want %" PRIu64 "\n",
                        a, b, m, got, want);
            }
        }
    }
}

static void test_modexp(void) {
    /* Edge cases, including the m == 1 contract fixed in modexp.asm. */
    check_u64("modexp(0,0,1)", modexp(0, 0, 1), 0);
    check_u64("modexp(5,0,1)", modexp(5, 0, 1), 0);
    check_u64("modexp(0,0,7)", modexp(0, 0, 7), 1);
    check_u64("modexp(5,0,7)", modexp(5, 0, 7), 1);
    check_u64("modexp(0,5,7)", modexp(0, 5, 7), 0);
    check_u64("modexp(2,10,1024)", modexp(2, 10, 1024), 0);
    check_u64("modexp(7,1,13)", modexp(7, 1, 13), 7);
    check_u64("modexp(100,5,7)", modexp(100, 5, 7), ref_powmod(100, 5, 7));
    check_u64("modexp(2,64,UINT64_MAX)", modexp(2, 64, UINT64_MAX), 1);
    check_u64("modexp(123,0,UINT64_MAX)", modexp(123, 0, UINT64_MAX), 1);
    check_u64("modexp(UINT64_MAX,UINT64_MAX,UINT64_MAX)",
              modexp(UINT64_MAX, UINT64_MAX, UINT64_MAX),
              ref_powmod(UINT64_MAX, UINT64_MAX, UINT64_MAX));

    static const u64 moduli[] = {
        1, 2, 3, 7, 10, 1024, 4294967291ULL, 9223372036854775807ULL,
        9223372036854775808ULL, UINT64_MAX - 1, UINT64_MAX};
    static const u64 bases[] = {
        0, 1, 2, 3, 7, 1000003, UINT64_MAX - 1, UINT64_MAX};
    static const u64 exponents[] = {
        0, 1, 2, 3, 17, 65537, UINT64_C(9223372036854775808), UINT64_MAX};

    for (unsigned i = 0; i < sizeof(moduli) / sizeof(moduli[0]); i++) {
        for (unsigned j = 0; j < sizeof(bases) / sizeof(bases[0]); j++) {
            for (unsigned k = 0; k < sizeof(exponents) / sizeof(exponents[0]); k++) {
                u64 m = moduli[i], b = bases[j], x = exponents[k];
                u64 got = modexp(b, x, m);
                u64 want = ref_powmod(b, x, m);
                checks++;
                if (got != want) {
                    failures++;
                    if (failures <= 40) {
                        fprintf(stderr,
                                "FAIL: modexp(%" PRIu64 ", %" PRIu64 ", %" PRIu64
                                ") = %" PRIu64 ", want %" PRIu64 "\n",
                                b, x, m, got, want);
                    }
                }
            }
        }
    }

    for (int i = 0; i < 5000; i++) {
        u64 m = rng_next();
        if (m == 0) {
            m = 1;
        }
        u64 base = rng_next();
        u64 exp = rng_next();
        if ((i & 3) == 0) {
            exp &= 0xffff; /* mix in short exponents */
        }
        u64 got = modexp(base, exp, m);
        u64 want = ref_powmod(base, exp, m);
        checks++;
        if (got != want) {
            failures++;
            if (failures <= 40) {
                fprintf(stderr,
                        "FAIL: modexp(%" PRIu64 ", %" PRIu64 ", %" PRIu64 ") = %" PRIu64
                        ", want %" PRIu64 "\n",
                        base, exp, m, got, want);
            }
        }
    }
}

static void test_modinv(void) {
    check_u64("modinv(1,2)", modinv(1, 2), 1);
    check_u64("modinv(3,7)", modinv(3, 7), 5);
    check_u64("modinv(2,4)", modinv(2, 4), 0);
    check_u64("modinv(0,5)", modinv(0, 5), 0);
    check_u64("modinv(5,1)", modinv(5, 1), 0);
    check_u64("modinv(0,1)", modinv(0, 1), 0);
    check_u64("modinv(3,UINT64_MAX)", modinv(3, UINT64_MAX), 0);
    check_u64("modinv(2,UINT64_MAX)", modinv(2, UINT64_MAX),
              UINT64_C(9223372036854775808));
    check_u64("modinv(4,UINT64_MAX)", modinv(4, UINT64_MAX),
              UINT64_C(4611686018427387904));
    check_u64("modinv(7,UINT64_MAX)", modinv(7, UINT64_MAX),
              UINT64_C(15811494920322472813));
    check_u64("modinv(UINT64_MAX-1,UINT64_MAX)",
              modinv(UINT64_MAX - 1, UINT64_MAX), UINT64_MAX - 1);
    check_u64("modinv(4294967291,UINT64_MAX)", modinv(4294967291ULL, UINT64_MAX),
              UINT64_C(8454757700271254186));

    /* Moduli across the full range, including m > 2^63, where normalization
     * uses the sign bit and a single conditional add. */
    for (int i = 0; i < 30000; i++) {
        u64 m = rng_next();
        if (m == 0) {
            m = 1;
        }
        if ((i & 1) == 0) {
            m |= UINT64_C(0x8000000000000000); /* force the high bit on */
        }
        u64 a = rng_next() % m;
        u64 got = modinv(a, m);
        u64 want = ref_modinv(a, m);
        checks++;
        if (got != want) {
            failures++;
            if (failures <= 40) {
                fprintf(stderr,
                        "FAIL: modinv(%" PRIu64 ", %" PRIu64 ") = %" PRIu64
                        ", want %" PRIu64 "\n",
                        a, m, got, want);
            }
        }
        if (got != 0) {
            /* The returned inverse must really be in [0, m) and satisfy a*x == 1. */
            checks++;
            if (got >= m || ref_mulmod(a, got, m) != 1) {
                failures++;
                if (failures <= 40) {
                    fprintf(stderr,
                            "FAIL: modinv(%" PRIu64 ", %" PRIu64 ") returned invalid "
                            "inverse %" PRIu64 "\n",
                            a, m, got);
                }
            }
        }
    }
}

static void test_primality(void) {
    static const u64 cases[] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 25, 49, 121, 341, 561, 1105, 1729, 2047,
        2465, 2821, 6601, 8911,
        3215031751ULL,       /* strong pseudoprime to the first few prime bases */
        341550071728321ULL,  /* strong pseudoprime to bases 2..17 */
        3825123056546413051ULL, /* strong pseudoprime to the first nine prime bases */
        2305843009213693951ULL, /* 2^61 - 1, prime */
        18446744073709551557ULL, /* 2^64 - 59, prime */
        18446744073709551533ULL, /* 2^64 - 83, prime */
        18446744073709551521ULL, /* 2^64 - 95, prime */
        18446744073709551615ULL, /* 2^64 - 1, composite */
        18446744073709551613ULL, /* 2^64 - 3, composite */
        18446744073709551519ULL, /* 2^64 - 97, composite */
        18446744073709551503ULL, /* 2^64 - 113, composite */
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        checks++;
        u64 got = is_prime(cases[i]);
        u64 want = ref_is_prime(cases[i]);
        if (got != want) {
            failures++;
            if (failures <= 40) {
                fprintf(stderr, "FAIL: is_prime(%" PRIu64 ") = %" PRIu64
                                ", want %" PRIu64 "\n",
                        cases[i], got, want);
            }
        }
    }
    /* The reference and the assembly must agree on large fixed primes. */
    check_u64("ref says 2^64-59 is prime", ref_is_prime(18446744073709551557ULL), 1);
    check_u64("is_prime(2^64-59)", is_prime(18446744073709551557ULL), 1);
    check_u64("is_prime(2^64-83)", is_prime(18446744073709551533ULL), 1);
    check_u64("is_prime(2^64-95)", is_prime(18446744073709551521ULL), 1);
    check_u64("is_prime(2^64-1)", is_prime(UINT64_MAX), 0);
    check_u64("is_prime(2^61-1)", is_prime(UINT64_C(2305843009213693951)), 1);
    check_u64("is_prime(3215031751)", is_prime(3215031751ULL), 0);
    check_u64("is_prime(341550071728321)", is_prime(341550071728321ULL), 0);
    check_u64("is_prime(3825123056546413051)",
              is_prime(3825123056546413051ULL), 0);

    for (int i = 0; i < 5000; i++) {
        u64 cand = rng_next();
        if ((i & 1) == 0) {
            cand &= 0xffffffffULL; /* mix in small values */
        }
        u64 got = is_prime(cand);
        u64 want = ref_is_prime(cand);
        checks++;
        if (got != want) {
            failures++;
            if (failures <= 40) {
                fprintf(stderr, "FAIL: is_prime(%" PRIu64 ") = %" PRIu64
                                ", want %" PRIu64 "\n",
                        cand, got, want);
            }
        }
    }
    /* Random odd candidates of every size, including primes. */
    for (int i = 0; i < 500; i++) {
        u64 cand = rng_next() | 1;
        u64 got = is_prime(cand);
        u64 want = ref_is_prime(cand);
        checks++;
        if (got != want) {
            failures++;
            if (failures <= 40) {
                fprintf(stderr, "FAIL: is_prime(%" PRIu64 ") = %" PRIu64
                                ", want %" PRIu64 "\n",
                        cand, got, want);
            }
        }
    }
}

static void reset_keygen(void) {
    n = 0;
    d = 0;
    phi = 0;
}

static void test_keygen(void) {
    u64 rc;

    p = 61;
    q = 53;
    e = 17;
    reset_keygen();
    rc = rsa_keygen();
    check_u64("keygen textbook rc", rc, 0);
    check_u64("keygen textbook n", n, 3233);
    check_u64("keygen textbook phi", phi, 3120);
    check_u64("keygen textbook d", d, 2753);

    p = 61;
    q = 53;
    e = 3121; /* e > phi == 3120, gcd(3121, 3120) == 1, d == 1 */
    reset_keygen();
    rc = rsa_keygen();
    check_u64("keygen e>phi rc", rc, 0);
    check_u64("keygen e>phi d", d, 1);

    p = 2;
    q = 3;
    e = 5;
    reset_keygen();
    rc = rsa_keygen();
    check_u64("keygen tiny rc", rc, 0);
    check_u64("keygen tiny n", n, 6);
    check_u64("keygen tiny phi", phi, 2);
    check_u64("keygen tiny d", d, 1);

    p = 4294967291ULL;
    q = 4294967279ULL;
    e = 65537;
    reset_keygen();
    rc = rsa_keygen();
    check_u64("keygen large rc", rc, 0);
    check_u64("keygen large n", n, UINT64_C(18446743979220271189));
    check_u64("keygen large phi", phi, UINT64_C(18446743970630336620));
    check_u64("keygen large d", d, UINT64_C(9331878932546167513));

    p = 15;
    q = 53;
    e = 17;
    check_u64("keygen composite p", rsa_keygen(), 1);
    p = 61;
    q = 91;
    e = 17;
    check_u64("keygen composite q", rsa_keygen(), 2);
    p = 61;
    q = 61;
    e = 17;
    check_u64("keygen p == q", rsa_keygen(), 3);
    p = 18446744073709551557ULL;
    q = 18446744073709551533ULL;
    e = 17;
    check_u64("keygen overflow", rsa_keygen(), 4);
    p = 61;
    q = 53;
    e = 16;
    check_u64("keygen e not coprime", rsa_keygen(), 5);
    p = 61;
    q = 53;
    e = 0;
    check_u64("keygen e == 0", rsa_keygen(), 5);

    /* Randomized keygen + round-trip against the references. */
    enum { POOL = 32, PAIRS = 300 };
    u64 pool[POOL];
    for (int i = 0; i < POOL; i++) {
        pool[i] = random_prime(UINT64_C(1) << 31, (UINT64_C(1) << 32) - 1);
    }
    for (int i = 0; i < PAIRS; i++) {
        u64 pv = pool[rng_next() % POOL];
        u64 qv = pool[rng_next() % POOL];
        if (pv == qv) {
            continue; /* distinctness is checked above */
        }
        u64 ev = 2 + (rng_next() % (UINT64_C(1) << 32));
        u64 exp_phi = (pv - 1) * (qv - 1);
        u64 exp_n = pv * qv;
        p = pv;
        q = qv;
        e = ev;
        reset_keygen();
        rc = rsa_keygen();
        if (ref_gcd(ev, exp_phi) != 1) {
            check_u64("random keygen non-coprime rc", rc, 5);
            continue;
        }
        u64 exp_d = ref_modinv(ev, exp_phi);
        check_u64("random keygen rc", rc, 0);
        check_u64("random keygen n", n, exp_n);
        check_u64("random keygen phi", phi, exp_phi);
        check_u64("random keygen d", d, exp_d);
        if (rc == 0) {
            u64 msg = rng_next() % n;
            u64 ct = rsa_encrypt(msg, e, n);
            u64 rec = rsa_decrypt(ct, d, n);
            check_u64("random encrypt matches pow", ct, ref_powmod(msg, e, n));
            check_u64("random decrypt round-trip", rec, msg);
        }
    }
}

static void test_wrappers(void) {
    check_u64("rsa_encrypt(65,17,3233)", rsa_encrypt(65, 17, 3233), 2790);
    check_u64("rsa_decrypt(2790,2753,3233)", rsa_decrypt(2790, 2753, 3233), 65);
    check_u64("rsa_encrypt(0,17,3233)", rsa_encrypt(0, 17, 3233), 0);
    check_u64("rsa_decrypt(0,2753,3233)", rsa_decrypt(0, 2753, 3233), 0);
    check_u64("rsa_encrypt(3232,17,3233)", rsa_encrypt(3232, 17, 3233),
              ref_powmod(3232, 17, 3233));
    check_u64("rsa_decrypt(3232,2753,3233)",
              rsa_decrypt(ref_powmod(3232, 17, 3233), 2753, 3233), 3232);
}

int main(void) {
    test_mod_mul();
    test_modexp();
    test_modinv();
    test_primality();
    test_keygen();
    test_wrappers();

    if (failures == 0) {
        printf("primitives: %d checks passed\n", checks);
        return 0;
    }
    fprintf(stderr, "primitives: %d of %d checks FAILED\n", failures, checks);
    return 1;
}
