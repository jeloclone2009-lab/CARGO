# CARGO — Contextual Associative Recurrent Graph Organizer

A complete, trainable, CPU-only language model written in **Logistics** (the `truck`
language, v1.8), with **CPW (Composite Precision Weights)** as its weight
representation.

CARGO is not a Transformer. Every token is processed by three sequential gated
recurrent routes (FAST → MEDIUM → SLOW), an adaptive refinement loop, a bounded
associative memory, and a consolidation head that predicts the next token.
Training is truncated backpropagation through time with analytic gradients;
inference reuses recurrent states and never recomputes the prompt.

```
build/cargo train --init seed/cargo-model.bin \
    --corpus data/corpus_big.txt --vocab data/bpe.tok \
    --embed 104 --fast 136 --med 168 --slow 144 \
    --steps 4000 --out build/cargo-model.bin
build/cargo generate --model build/cargo-model.bin --prompt "The " --max 100
build/cargo bench --model build/cargo-model.bin
build/cargo info --model build/cargo-model.bin
```

## Requirements

* Linux x86-64 or aarch64, `cc` (gcc or clang) for linking, `libm`.
* The bundled compiler `vendor/truck` (Logistics v1.8) and its `vendor/std`.
* No GPU, no CUDA, no OpenCL, no external ML runtime.

## Build and test

```sh
./build.sh        # builds build/cargo and the three test binaries
./run_tests.sh    # CPW, gradient and architecture suites
```

`run_tests.sh` prints `ALL TEST SUITES PASSED` when everything passes.

## Train in the cloud for free

The repo ships a GitHub Actions workflow (`.github/workflows/train.yml`) that
builds and tests CARGO, expands the English corpus toward 256 MiB from up to
1,000 Project Gutenberg books, resumes a cached checkpoint, and uploads the
trained model. The default run is 60,000 steps and stays below GitHub's
six-hour hosted-job limit at the measured CPU training rate. See
**[docs/CLOUD_TRAINING.md](docs/CLOUD_TRAINING.md)** for setup, data provenance,
cache recovery, and training limits.

## Command line

| command | purpose |
| --- | --- |
| `bpe` | train a byte-level BPE tokenizer and save it to a `.tok` file |
| `train` | train a model on a corpus (or the built-in synthetic corpus) |
| `generate` | load a checkpoint and generate text |
| `bench` | measure parameters, size, throughput, latency, CPW error and overhead |
| `info` | inspect a checkpoint |

`bpe` options: `--corpus FILE --merges N --sample-bytes N --out FILE`. The
tokenizer is trained on a prefix of the corpus (default 2 MiB); the command
reports the compression ratio and verifies an encode/decode round trip.

`train` options: `--corpus FILE --steps N --out FILE --init FILE --ckpt-every N
--seq-len N --batch N --lr-milli N --seed N --embed N --fast N --med N --slow N
--mem-cap N --topk N --cycles N --merges N --sample-bytes N --vocab FILE
--ids-cache FILE`. `--init` resumes from a checkpoint (the architecture comes
from the file, the schedule from the command line); with `--ckpt-every N` a
checkpoint is written every N steps. By default the tokenizer is trained on the
fly from the corpus (`--merges`, `--sample-bytes`); `--vocab` loads a tokenizer
built earlier with `cargo bpe`. Token ids are cached in `--ids-cache`
(default `build/corpus.ids`) keyed by corpus hash and vocabulary size.

`generate` options: `--model FILE --prompt TEXT --max N --temp 1000 --greedy 0|1
--mode 0..3 --cycles N --seed N --rep 0..1000`.

## What is implemented

* **Byte-level BPE tokenizer.** 260 base ids (PAD/UNK/BOS/EOS + all 256 bytes)
  plus learned merge rules; greedy frequency training with exact incremental
  pair counts, in-order merge encoding, exact round trip for any byte string,
  standalone `.tok` files and an on-disk pre-tokenized corpus cache. See
  `docs/ARCHITECTURE.md` section 2.
* **CARGO routes.** FAST, MEDIUM and SLOW are compact gated recurrent units.
  Each route fuses its update gate and candidate into one `2n × in` matrix, so
  extra capacity costs no extra parameters. FAST sees the token embedding, the
  previous FAST state and the refinement feedback; MEDIUM sees FAST and the
  previous MEDIUM state; SLOW sees MEDIUM, the previous SLOW state and the
  retrieved memory context. The routes run strictly in order for every token.
* **Adaptive Refinement Cycles.** One pass is mandatory; further cycles run
  while a learned halting unit and a representation-change measure allow it,
  bounded by `max_cycles`. The feedback `Q_k` is a damped linear projection of
  the previous cycle's SLOW state. Persistent states are committed exactly once
  per token, after the last accepted cycle.
* **Warehouse Memory.** A bounded key/value store with cosine retrieval, top-k
  selection, selective writes gated by novelty, usage/age eviction, persistence
  and reset. Retrieval can scan the whole store or a bounded recent window.
* **Consolidation and prediction.** `Z = Wf F + Wm M + Ws S + Wr R + b`, then
  `logits = Wo Z + bo` and a numerically stable softmax.
* **CPW.** One logical parameter = sign + binary exponent + four 16-bit
  mantissa chunks (62-bit mantissa). Exact encode/decode, limb arithmetic,
  four precision modes, validation and serialization.
* **Training.** AdamW over logical parameters, global-norm clipping, gradient
  accumulation, truncated BPTT, deferred memory writes, metrics, checkpoints.
* **Inference.** Greedy or sampled decoding, temperature, repetition penalty,
  EOS handling, state reuse, CPW precision modes.
* **Persistence.** Versioned checkpoints with configuration, vocabulary, CPW
  weights, optimizer moments, memory state and an FNV-1a integrity hash.

## Data

The starter `data/corpus_big.txt` contains fourteen Project Gutenberg books
plus the original small logistics corpus. The cloud workflow expands this
corpus toward 256 MiB using up to 1,000 English books. The builder uses the
Gutendex catalog and Project Gutenberg's high-speed mirror; it caches raw books,
strips Gutenberg boilerplate, normalises whitespace, and writes
`data/gutenberg_manifest.csv` with source details.

```sh
python3 scripts/build_corpus.py --max-books 1000 --target-mb 256
python3 scripts/build_corpus.py --skip-download  # use already downloaded files
```

See [data/SOURCES.md](data/SOURCES.md) for data selection and copyright notes.

## Continue training the bundled model

```sh
./build/cargo train --init seed/cargo-model.bin \
    --corpus data/corpus_big.txt --vocab data/bpe.tok \
    --steps 6000 --batch 2 --lr-milli 1 \
    --ckpt-every 2000 --out build/cargo-model.bin
./build/cargo train --init build/cargo-model.bin \
    --corpus data/corpus_big.txt --vocab data/bpe.tok \
    --steps 3000 --batch 2 --lr-milli 1 \
    --out build/cargo-model.bin
```

To keep the bundled checkpoint compatible, do not overwrite `data/bpe.tok`.
Build a new tokenizer only when starting a fresh model from scratch.

## Results (measured on this machine)

| metric | value |
| --- | --- |
| parameters (shipped model) | 1,000,005 |
| tokenizer | byte-level BPE, 260 + 2,040 merges = 2,300 tokens, 3.27 bytes/token |
| tokenizer round trip | exact for every byte string (256-byte test incl. NUL/UTF-8) |
| training corpus | 7.9 MB public-domain English (14 books), 2,417,745 tokens |
| CPW storage | 24,000,120 bytes (24 B/parameter) |
| fp32 storage | 4,000,020 bytes |
| inference | 2,808 tokens/s, 356 µs/token |
| training | 380 tokens/s, 2,628 µs/token |
| CPW dot product (full) | 105,703 k elements/s |
| float32 dot product | 1,820,444 k elements/s (16.6x faster) |
| CPW low-mode max relative error | 1.2e-4 (modes 1–3 exact) |
| gradient check (1,203 parameters, populated memory) | worst absolute error 1.5e-3, 0 mismatches |
| test suites | 62 checks + CPW + gradients, 0 failures |
| training result | 5,000 steps, loss 7.74 (uniform) -> ~5.2 nats/token (~181 perplexity) |

The CPW modes above medium are exact for these weights because the training
master copy is float32 (24-bit significand), which already fits in two chunks.
Low mode (one chunk, 14 significant bits) is the only mode with measurable error.

## Repository layout

```
src/cpw.truck      CPW representation, arithmetic, precision modes, serialization
src/core.truck     configuration, BPE tokenizer, serialization helpers
src/model.truck    CARGO routes, refinement, memory, forward and backward passes
src/train.truck    optimizer, dataset, training loop, checkpoints
src/main.truck     command line (bpe / train / generate / bench / info)
src/util.truck     formatting, RNG, softmax, vector primitives, allocation
seed/cargo-model.bin bundled 5,000-step checkpoint used to start cloud training
tests/cpw_test.truck    CPW encoding, arithmetic, precision, serialization
tests/grad_test.truck   finite-difference gradient check over every parameter
tests/test_all.truck    architecture, training, BPE, checkpoint and inference suite
data/raw/               cached Project Gutenberg plain-text source files (generated)
data/corpus_big.txt     cleaned, expanded English training corpus (generated)
data/gutenberg_manifest.csv selected books and source details (generated)
data/corpus.txt         the original small synthetic logistics corpus (kept)
data/SOURCES.md         corpus provenance and copyright-filter notes
data/bpe.tok            trained tokenizer (260 + 2040 merges)
scripts/build_corpus.py corpus builder (download, clean, concatenate)
docs/ARCHITECTURE.md    design and mathematics (incl. the tokenizer, section 2)
docs/BENCHMARKS.md      measurement methodology and results
vendor/                 the Logistics v1.8 compiler and standard library
```

## Language notes

The implementation stays inside the documented Logistics v1.8 surface:
`ship` functions, explicit `dispatch`, `cargo`/`seal` bindings, `record`
structures, `check ALL` checklists, `until`/`cycle`/`route` loops, fixed-size
arrays and `convert`. Four behaviours of this compiler version shaped the code
and are documented in `docs/ARCHITECTURE.md`:

1. Two `make` allocations in one function body can share a stack slot, so every
   buffer is allocated in its own helper function.
2. A record that owns slices can lose field contents when returned by value, so
   `Vocab`, `Loaded` and `Model` are passed as pointers.
3. `transit_mut` on a record parameter does not write through, so mutable
   records use `ptr<T>`.
4. `until cond` loops while `cond` is false; every loop in the code base states
   its exit condition.
5. `int` is 64-bit wide (`int32` exists separately), so byte-based `memcpy` of
   `n * 4` silently truncates an `int` slice; int blocks are copied element-wise
   and serialized as explicit little-endian `int32`.
6. Scratch buffers that hold `2n` gate|candidate blocks must be sized for the
   widest route, which is not always SLOW (the shipped model has MEDIUM = 168 >
   SLOW = 144).

## Honest limitations

* The shipped model has exactly 1,000,005 parameters and was trained for 5,000
  steps (480k token positions, about a fifth of one epoch) on 7.9 MB of
  public-domain English. It produces English-shaped text with real words,
  punctuation and line structure, but it repeats, drifts and invents non-words;
  training loss plateaus around 5.2 nats/token (~181 perplexity). It does not
  produce fluent language, and no claim of general language ability is made.
* The reported loss is a training-window loss; no held-out validation split was
  carved from the corpus.
* Warehouse Memory retrieval is exact top-k over a scan (or a bounded recent
  window). It is not a learned index.
* The halting unit is trained with a stability target, not with a differentiable
  ponder cost; the discrete stopping decision itself is outside the gradient.
* Memory writes are outside gradient propagation by design: keys and values are
  state, not parameters.
* CPW arithmetic is 15x slower than float32 for dot products, which is why hot
  loops decode once per weight and compute in float32.
* Recurrent state is reset per sequence and is not serialized separately; memory
  state and weights travel in the checkpoint. `--save-state` is not implemented.
* Batch elements are processed sequentially. The language offers
  `dispatch ALL`, but the routes inside one token are dependent, and sharing the
  gradient buffers across threads would require a reduction layer that is not
  part of this implementation.
