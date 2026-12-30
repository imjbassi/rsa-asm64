#!/usr/bin/env python3
"""Differential CLI tests for rsa-asm64 against Python's arbitrary-precision ints.

Every valid case is checked for:
  * exit code 0 and "round-trip OK" on stdout
  * n, phi, d, ciphertext and recovered matching Python's pow()/pow(e, -1, phi)
Invalid numeric arguments must be rejected with an "invalid number" error and a
nonzero exit code (never silently parsed as 0 or saturated to UINT64_MAX).

Usage: python3 tests/test_differential.py [path-to-rsa-binary]
"""
import random
import subprocess
import sys

UINT64_MAX = 2**64 - 1
WITNESSES = (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37)

checks = 0
failures = []


def check(condition, message):
    global checks
    checks += 1
    if not condition:
        failures.append(message)
        if len(failures) <= 40:
            print("FAIL: " + message, file=sys.stderr)


def is_prime(n):
    """Deterministic Miller-Rabin for 64-bit n (same proven witness set)."""
    if n < 2:
        return False
    for w in WITNESSES:
        if n == w:
            return True
        if n % w == 0:
            return False
    odd = n - 1
    twos = 0
    while odd % 2 == 0:
        odd //= 2
        twos += 1
    for w in WITNESSES:
        x = pow(w, odd, n)
        if x in (1, n - 1):
            continue
        for _ in range(twos - 1):
            x = x * x % n
            if x == n - 1:
                break
        else:
            return False
    return True


def random_prime(rng, lo, hi):
    while True:
        candidate = rng.randrange(lo, hi + 1) | 1
        if is_prime(candidate):
            return candidate


def run(binary, args):
    return subprocess.run(
        [binary, *[str(a) for a in args]],
        capture_output=True,
        text=True,
    )


def parse_output(stdout):
    fields = {}
    for line in stdout.splitlines():
        if "=" in line:
            key, value = line.split("=", 1)
            fields[key.strip()] = value.strip()
    return fields


def check_valid_case(binary, p, q, e, m, label):
    n = p * q
    phi = (p - 1) * (q - 1)
    if not (is_prime(p) and is_prime(q) and p != q):
        raise AssertionError("bad test vector: p/q not distinct primes")
    if n > UINT64_MAX:
        raise AssertionError("bad test vector: p*q overflows")
    try:
        d = pow(e, -1, phi)
    except ValueError:
        raise AssertionError("bad test vector: gcd(e, phi) != 1")
    c = pow(m, e, n)

    proc = run(binary, [p, q, e, m])
    check(proc.returncode == 0,
          f"{label}: exit {proc.returncode}, stderr={proc.stderr.strip()!r}")
    check(proc.stderr == "", f"{label}: unexpected stderr {proc.stderr.strip()!r}")
    out = proc.stdout
    fields = parse_output(out)
    check("round-trip OK" in out, f"{label}: missing 'round-trip OK'")
    for name, expected in (("n", n), ("phi", phi), ("d", d),
                           ("ciphertext", c), ("recovered", m)):
        got = fields.get(name)
        check(got == str(expected),
              f"{label}: {name}={got!r}, expected {expected}")


def test_valid(binary, rng):
    # Textbook vector and message edge values: 0, 1, n-2, n-1.
    textbook = (61, 53, 17, 3233)
    for m in (0, 1, 2, 65, 3231, 3232):
        check_valid_case(binary, *textbook[:3], m, f"textbook m={m}")

    # Tiny key: p=2, q=3, e=5 (d=1).
    for m in (0, 1, 5):
        check_valid_case(binary, 2, 3, 5, m, f"tiny m={m}")

    # e == 1 (d == 1): ciphertext equals the message.
    check_valid_case(binary, 61, 53, 1, 65, "e=1")
    # e > phi: e=3121, phi=3120 -> d=1.
    check_valid_case(binary, 61, 53, 3121, 65, "e=3121 (>phi)")
    # A modulus near 2^64 (phi > 2^63) with a large message.
    big = (4294967291, 4294967279, 65537, 18446743979220271188)
    check_valid_case(binary, *big, "near-2^64 m=n-1")
    check_valid_case(binary, *big[:3], 0, "near-2^64 m=0")

    # Randomized differential cases across the full 32-bit prime range.
    prime_lo, prime_hi = 1 << 30, (1 << 32) - 1
    tested = 0
    while tested < 250:
        p = random_prime(rng, prime_lo, prime_hi)
        q = random_prime(rng, prime_lo, prime_hi)
        if p == q:
            continue
        phi = (p - 1) * (q - 1)
        n = p * q
        e = rng.randrange(2, 1 << 32)
        try:
            pow(e, -1, phi)
        except ValueError:
            continue
        m = rng.randrange(0, n)
        check_valid_case(binary, p, q, e, m, f"random #{tested}")
        tested += 1


def test_invalid_numbers(binary):
    bad_numbers = [
        "abc", "-1", "+61", "1_000", "0x3d", "61abc", "61.0", "nan",
        "", " 61", "61 ", "\t61", "18446744073709551616",
        "99999999999999999999999999999999", "\u0663\u0661",  # Arabic-Indic digits
    ]
    # Exercise every argument position (p, q, e, message).
    for pos in range(4):
        for bad in bad_numbers:
            args = ["61", "53", "17", "65"]
            args[pos] = bad
            proc = run(binary, args)
            label = f"invalid arg {pos}={bad!r}"
            check(proc.returncode == 1,
                  f"{label}: expected exit 1, got {proc.returncode}")
            check("invalid number" in proc.stderr,
                  f"{label}: missing 'invalid number' in stderr {proc.stderr.strip()!r}")
            check("is not prime" not in proc.stderr,
                  f"{label}: was misreported as a primality error")
            check(proc.stdout == "",
                  f"{label}: wrote to stdout: {proc.stdout.strip()!r}")

    # UINT64_MAX is a valid number (it is then rejected as composite, not as a
    # parse error), and leading zeros are accepted.
    proc = run(binary, ["18446744073709551615", "53", "17", "65"])
    check(proc.returncode == 1, "UINT64_MAX p: expected exit 1")
    check("invalid number" not in proc.stderr,
          "UINT64_MAX p: must parse, not be reported as invalid")
    check("p (18446744073709551615) is not prime" in proc.stderr,
          "UINT64_MAX p: expected primality rejection")

    proc = run(binary, ["00061", "053", "017", "065"])
    check(proc.returncode == 0, "leading zeros: expected success")
    fields = parse_output(proc.stdout)
    check(fields.get("ciphertext") == "2790", "leading zeros: wrong ciphertext")

    # Non-numeric checks do not mask the existing semantic errors.
    proc = run(binary, ["61", "53", "17", "5000"])
    check(proc.returncode == 1, "message range: expected exit 1")
    check("must be smaller than n" in proc.stderr,
          "message range: expected range error")
    proc = run(binary, ["61", "53", "16", "65"])
    check(proc.returncode == 1, "non-coprime e: expected exit 1")
    check("not coprime" in proc.stderr, "non-coprime e: expected coprime error")
    proc = run(binary, ["15", "53", "17", "65"])
    check(proc.returncode == 1, "composite p: expected exit 1")
    check("p (15) is not prime" in proc.stderr, "composite p: expected prime error")


def main():
    binary = sys.argv[1] if len(sys.argv) > 1 else "./rsa"
    rng = random.Random(20261230)
    test_valid(binary, rng)
    test_invalid_numbers(binary)
    if failures:
        print(f"differential: {len(failures)} of {checks} checks FAILED",
              file=sys.stderr)
        return 1
    print(f"differential: {checks} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
