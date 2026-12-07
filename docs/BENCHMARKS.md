# CARGO Benchmarks

All numbers below were produced by `build/cargo bench --model build/cargo-model.bin`
and the test binaries on the machine used to develop this project (x86-64 Linux,
LLVM 19 backend, `-O2`, bounds checks enabled). They are measurements, not
estimates. Absolute numbers will differ on other CPUs; the ratios are the
meaningful part.

## Model

| property | value |
| --- | --- |
| tokenizer | byte-level BPE, 260 + 2,040 merges = 2,300 tokens |
| tokenizer compression | 3.34 bytes/token on the 2 MiB training sample |
| embedding / FAST / MEDIUM / SLOW | 104 / 136 / 168 / 144 |
| memory | 512 entries × 64 dimensions, top-16 |
| maximum refinement cycles | 4 |
| parameters | 1,000,005 |
| CPW storage | 24,000,120 bytes (24 bytes/parameter) |
| float32 storage | 4,000,020 bytes (4 bytes/parameter) |
| training memory (estimate) | 18,383,952 bytes |
| inference memory (estimate) | 4,001,812 bytes |

The parameter count lands within 5 parameters of exactly one million. The
largest blocks are the token embedding (2300 × 104) and the output projection
(2300 × 144); the three routes and the combiner contribute ~450k parameters.
`pre`/`dpre` scratch buffers are sized for the widest route (MEDIUM, 168), which
no longer has to be the SLOW route.

The memory figures are estimates computed from the configuration: parameters,
gradients and Adam moments for training, plus the per-cycle activation tape;
parameters plus the three recurrent states for inference. They exclude the
loaded CPW checkpoint (24 MB), which is decoded once and can be released.

CPW costs 6x the storage of float32 because every parameter stores a sign, an
exponent and four 16-bit chunks. That is the price of carrying 62 bits of
mantissa and an explicit scale in a portable format.

## Tokenizer

| measurement | value |
| --- | --- |
| merge rules trained (2040 requested) | 2,040 |
| training time on a 2 MiB sample | ~4 s |
| sample encode (2,097,152 bytes) | 626,724 tokens + BOS/EOS |
| encode/decode round trip | exact (all 256 byte values covered by tests) |
| corpus tokenisation | 7,918,866 bytes -> 2,417,745 tokens (3.27 bytes/token) |
| train startup with ids cache (load + 2 steps) | 0.68 s |

## Throughput and latency

| measurement | value |
| --- | --- |
| inference | 2,808 tokens/s |
| inference latency | 356 µs/token |
| training | 380 tokens/s |
| training latency | 2,628 µs/token |
| memory retrieval, exact scan | 356 µs/token |
| memory retrieval, bounded window | 358 µs/token |
| refinement cycles on the benchmark prompt | 1–3 (adaptive) |

Training is ~7.4x slower than inference because it runs the backward pass
through every executed cycle and re-encodes all one million weights into CPW
after each optimizer step. Inference is 9x slower than the 117k-parameter
reference model (24.9k tokens/s), which is consistent with the parameter count
and the 512-entry memory scan dominating the per-token cost.

The two memory modes measure the same here because the route computation
dominates the per-token cost at this model size; the bounded window removes
scan work but the routes still run.

## CPW arithmetic overhead

Dot product of 4,096 elements, 20 repetitions:

| implementation | throughput |
| --- | --- |
| float32 | 1,820,444 k elements/s |
| CPW mode 0 (1 chunk) | 109,665 k elements/s |
| CPW mode 1 (2 chunks) | 111,002 k elements/s |
| CPW mode 2 (3 chunks) | 112,993 k elements/s |
| CPW mode 3 (4 chunks) | 105,703 k elements/s |

CPW arithmetic is about 16.6x slower than float32 for the same dot product. The
four modes cost nearly the same because the dominant cost is decoding each
value, not the number of chunks used. This is why the model decodes each weight
once into float32 and computes in float32: converting inside a hot loop would
be slower than the arithmetic it replaces.

## Numerical error of precision modes

Maximum relative error over all 1,000,005 weights, compared with the full CPW
decode:

| mode | max relative error | mean relative error |
| --- | --- | --- |
| 0 Low | 1.219e-4 | 4.398e-5 |
| 1 Medium | 0 | 0 |
| 2 High | 0 | 0 |
| 3 Full | 0 | 0 |

Modes 1–3 are exact for this checkpoint because the training master copy is
float32, whose 24-bit significand already fits in two chunks. Low mode keeps
14 significant bits and is the only mode with measurable error (bound 2^-13,
measured 1.2e-4). With float64 master weights the higher modes would become
meaningful.

## Gradient correctness

`tests/grad_test.truck` compares every parameter gradient with a central
finite difference of the same objective:

| measurement | value |
| --- | --- |
| parameters checked | 1,203 (all, with a populated memory) |
| mismatches | 0 |
| worst absolute error | 1.5e-3 |

The gradient check populates Warehouse Memory first and retrieves every entry,
so the query gradient is covered. The remaining absolute error is float32
finite-difference noise; deliberately breaking a gradient path produces
immediate mismatches.

## Training runs

| phase | corpus | steps | tokens | loss at the end | throughput |
| --- | --- | --- | --- | --- | --- |
| 1 (lr 0.001) | `data/corpus_big.txt` (7.9 MB English) | 4,000 | 384,000 | 7.74 -> 5.5–6.0 | 363 tokens/s |
| 2 (lr 0.0005, resumed) | same | 1,000 | 96,000 | 5.21 | 380 tokens/s |

Total: 5,000 optimizer steps, 480,000 token positions, ~21.8 minutes of wall
clock on one CPU core. `seq_len` was 96 tokens, batch 2 (192 positions per
step). The loss is cross entropy in nats per BPE token over 2,300 tokens; the
uniform baseline is ln(2300) = 7.74, so the final training loss of ~5.2 nats
corresponds to a perplexity of ~181 (from 2,300). No held-out split was carved
from the corpus, so this is a training-window loss, not an evaluation score.

Typical refinement cycles rose from 1 (early) to 3 (late) as the halting unit
learned to let the SLOW state settle longer.

Greedy generation from the final checkpoint produces English-shaped text with
real words and plausible punctuation, but it repeats and drifts, e.g.

```
prompt:  The
output:  son and papered him out the mighty and say to me. I have not been
         unknown to me to me that I was a very fitcheners for you again and
         say to me to me that I was a very fitcheners for
```

Sampled decoding (temperature 0.9, repetition penalty 0.4) is more varied but
contains non-words and no coherent meaning. That is the honest result at this
scale: the architecture trains, converges and generates, but 1M recurrent
parameters over one third of an epoch of 7.9 MB do not produce fluent prose.
No claim of language ability beyond this is made.

## Test suite

| suite | checks | failures |
| --- | --- | --- |
| `cpw_test` | 19 | 0 |
| `grad_test` | 1,203 parameters | 0 |
| `test_all` | 62 (16 of them BPE) | 0 |

## Reproducing

```sh
python3 scripts/build_corpus.py        # optional: rebuild data/corpus_big.txt
./build.sh
./run_tests.sh
./build/cargo bpe --corpus data/corpus_big.txt --merges 2040 --out data/bpe.tok
./build/cargo train --corpus data/corpus_big.txt --vocab data/bpe.tok \
    --embed 104 --fast 136 --med 168 --slow 144 --mem-cap 512 --topk 16 \
    --steps 4000 --seq-len 96 --batch 2 --lr-milli 1 --ckpt-every 1000 \
    --out build/cargo-model.bin
./build/cargo train --corpus data/corpus_big.txt --vocab data/bpe.tok \
    --embed 104 --fast 136 --med 168 --slow 144 --mem-cap 512 --topk 16 \
    --steps 1000 --seq-len 96 --batch 2 --lr-milli 500 --init build/cargo-model.bin \
    --out build/cargo-model.bin
./build/cargo bench --model build/cargo-model.bin
```
