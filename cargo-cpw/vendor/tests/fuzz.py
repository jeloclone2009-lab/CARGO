#!/usr/bin/env python3
# tests/fuzz.py — Phase 8 differential fuzzing: the seed compiler and the
# self-hosted compiler (truck2) must behave identically on every input.
#
#   python3 tests/fuzz.py <rounds> [seed]
#
# Mutants come from two families:
#   1. mutated corpus files — truncate / byte flip / token insertion /
#      line delete / line duplicate at random positions
#   2. token soup — random token sequences from the language's keyword,
#      punctuation and literal pool
#
# For every mutant and every frontend dump mode, both compilers must print
# byte-identical stdout and exit with the same code (0/1/2 — a crash is a
# failure). Found mismatches are kept under tests/fuzz_fail/.

import os
import random
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = os.path.join(ROOT, "tests", "fuzztmp")
FAILS = os.path.join(ROOT, "tests", "fuzz_fail")

SEED = os.path.join(ROOT, "truck")
SELF = os.path.join(ROOT, "truck2")

SOUP_TOKENS = [
    "cargo", "seal", "record", "ship", "dispatch", "need", "want", "deliver",
    "if", "else", "loop", "break", "continue", "true", "false", "nothing",
    "and", "or", "not", "extern", "import", "make", "drop", "addr", "convert",
    "nowhere", "{", "}", "(", ")", "[", "]", ",", ".", "^", "+", "-", "*", "/",
    "%", "==", "!=", "<", ">", "<=", ">=", "=", ":", "->", "<", "i32",
    "x", "n", "int", "byte", "float", "str", "bool", "void", "ptr", "slice",
    "main", "report", "42", "3.5", '"hi"', "'a'", "1i32",
    "check", "ALL", "ANY", "NONE", "group", "passed", "failed", "route",
    "repeat", "until", "cycle", "skip", "abort", "handoff", "transit",
    "transfer", "release", "manifest", "warehouse", "in", "as",
]

MODES = ["--dump-tokens", "--dump-ast", "--dump-diags", "--dump-typed"]


def corpus_files():
    out = []
    for d in ["tests", "tests/errors", "tests/programs", "std", "self"]:
        full = os.path.join(ROOT, d)
        for name in sorted(os.listdir(full)):
            if name.endswith(".truck"):
                out.append(os.path.join(full, name))
    return out


def mutate(src, rng):
    kind = rng.randrange(5)
    data = src
    if kind == 0 and len(data) > 1:  # truncate
        pos = rng.randrange(1, len(data))
        return data[:pos]
    if kind == 1 and len(data) > 0:  # byte flip
        pos = rng.randrange(len(data))
        c = data[pos]
        repl = rng.choice('{ } ( ) [ ] , " \' : ; < > = + - * / % ^ . \n \t 0 1 a Z \\ @ #'.split())
        return data[:pos] + repl + data[pos + 1:]
    if kind == 2:  # token insert
        pos = rng.randrange(len(data) + 1)
        tok = rng.choice(SOUP_TOKENS)
        return data[:pos] + " " + tok + " " + data[pos:]
    lines = data.split("\n")
    if len(lines) < 2:
        return data
    if kind == 3:  # line delete
        i = rng.randrange(len(lines))
        del lines[i]
        return "\n".join(lines)
    i = rng.randrange(len(lines))  # line duplicate
    lines.insert(i, lines[i])
    return "\n".join(lines)


def token_soup(rng):
    n = rng.randrange(3, 40)
    parts = []
    for _ in range(n):
        parts.append(rng.choice(SOUP_TOKENS))
    return " ".join(parts)


def run(binary, path, mode):
    try:
        p = subprocess.run([binary, path, mode], capture_output=True, timeout=30)
        return p.returncode, p.stdout
    except subprocess.TimeoutExpired:
        return 99, b"TIMEOUT"


def main():
    rounds = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 12345
    rng = random.Random(seed)
    os.makedirs(TMP, exist_ok=True)
    os.makedirs(FAILS, exist_ok=True)
    files = corpus_files()
    checked = 0
    bad = 0
    for r in range(rounds):
        if r % 3 == 2:
            text = token_soup(rng)
        else:
            src_path = rng.choice(files)
            with open(src_path, "rb") as f:
                text = mutate(f.read().decode("utf-8", "replace"), rng)
        mpath = os.path.join(TMP, "mutant.truck")
        with open(mpath, "w") as f:
            f.write(text)
        for mode in MODES:
            r1, o1 = run(SEED, mpath, mode)
            r2, o2 = run(SELF, mpath, mode)
            checked += 1
            if r1 != r2 or o1 != o2:
                bad += 1
                tag = "crash" if (r1 > 2 or r2 > 2) else "diff"
                name = "m%d_%s_%s" % (r, mode.strip("-"), tag)
                with open(os.path.join(FAILS, name + ".truck"), "w") as f:
                    f.write(text)
                with open(os.path.join(FAILS, name + ".out"), "w") as f:
                    f.write("seed rc=%d\n%s\nself rc=%d\n%s\n" % (r1, o1.decode("utf-8", "replace"), r2, o2.decode("utf-8", "replace")))
                print("MISMATCH %s (%s): seed rc=%d self rc=%d" % (name, mode, r1, r2))
        sys.stdout.write("\rround %d/%d, %d checks, %d mismatches" % (r + 1, rounds, checked, bad))
        sys.stdout.flush()
    print()
    print("fuzz: %d comparisons, %d mismatches" % (checked, bad))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
