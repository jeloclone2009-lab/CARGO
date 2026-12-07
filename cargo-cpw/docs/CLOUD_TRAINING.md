# Train CARGO with a large corpus on GitHub Actions

CARGO is a scalar CPU model. The current implementation has no CUDA, GPU,
OpenCL, or accelerator backend, so use a standard Linux CPU runner.

## What the workflow does

`.github/workflows/train.yml` is configured to:

1. Restore the most recent cached model checkpoint, tokenized-corpus cache, and
   downloaded Gutenberg books.
2. Expand the English training corpus toward **256 MiB**, using up to **1,000
   books**. The values can be changed when manually starting a workflow.
3. Rebuild the Logistics compiler from source, build CARGO, and run all test
   suites.
4. Resume the existing checkpoint and train for **60,000 steps** by default.
5. Generate a sample and upload the checkpoint, logs, and source manifest as
   an Actions artifact.

The corpus builder uses Gutendex to discover catalog entries, then fetches
plain-text files from Project Gutenberg's high-speed mirror. It reuses files
from the Actions cache, so later runs do not redownload the same books. The
builder filters for English books marked not copyrighted in the catalog and
requires all listed authors, translators, and editors to have recorded death
years no later than 1950. This filter is conservative, not a legal guarantee;
check local copyright law before redistributing or using the texts outside
personal experimentation. The exact files selected are listed in
`data/gutenberg_manifest.csv`.

## Start training

Push the project to a GitHub repository. In the repository, open **Actions** →
**CARGO training** → **Run workflow**. The default settings are:

| Setting | Default | Available values |
| --- | ---: | --- |
| Training steps | 60,000 | 20,000 / 40,000 / 60,000 |
| Maximum books | 1,000 | 250 / 500 / 1,000 |
| Raw corpus target | 256 MiB | 64 / 128 / 256 MiB |

A 60,000-step run processes 5.76 million token positions because the current
configuration uses sequence length 48 and batch size 2. The benchmark in
`docs/BENCHMARKS.md` measured about 380 tokens/second on one x86-64 core, so
60,000 steps is roughly 4.2 hours at that measured rate. Actual runner speed
and corpus preparation time vary. GitHub-hosted jobs have a six-hour execution
limit; the workflow uses a 350-minute timeout to leave a safety margin.

The trainer samples random windows from the whole corpus. A step count is not
an epoch count: 5.76 million token positions do not guarantee that every
position in a 256 MiB corpus has been seen. Run the workflow repeatedly to
continue training and gradually sample more of the larger corpus.

## Checkpoints and repeat runs

The Actions cache stores:

- `build/cargo-model.bin` — model weights, optimizer moments, memory state,
  vocabulary, and training step;
- `build/corpus.ids` — the corpus encoded with the fixed tokenizer;
- `data/raw/` and `data/corpus_big.txt` — downloaded source files and the
  assembled corpus.

Each run writes a new immutable cache key and restores the latest matching
`cargo-state` entry. The workflow also uploads the model as an artifact. Cache
entries can be evicted. To preserve the latest checkpoint after a long pause,
download the model before the artifact expires, place it at
`build/cargo-model.bin`, then force-add and push it (`git add -f
build/cargo-model.bin`). The workflow uses that file before falling back to
`seed/cargo-model.bin`.

**Keep `data/bpe.tok` unchanged while resuming the existing checkpoint.** The
model's output embedding rows depend on token IDs. Replacing the tokenizer
requires starting a fresh model; matching vocabulary size alone is not enough
to preserve token meanings.

## Important limits and cost

- Standard GitHub-hosted runners are free for public repositories. Private
  repository usage depends on the account's included Actions minutes.
- The GitHub Actions cache has a separate repository storage budget (10 GB on
  the standard plans described by GitHub). The corpus cache is intentionally
  capped at 256 MiB to keep it practical.
- Each GitHub-hosted job can run for at most six hours. The workflow is
  intentionally limited to one 350-minute training job per run.
- CARGO is currently single-threaded for the dependent per-token routes. A
  bigger CPU runner or a GPU will not make this implementation train faster
  without code changes to parallelize or accelerate its kernels.
- The training corpus is literature-heavy. More data increases exposure to
  varied text, but does not by itself increase model capacity or guarantee
  fluent output.
- The current trainer reports training-window loss; it does not yet calculate
  a held-out validation loss.

## Manual local corpus build

On a machine with Python 3.10+ and internet access:

```sh
python3 scripts/build_corpus.py --max-books 1000 --target-mb 256
```

To rebuild from already downloaded files without network access:

```sh
python3 scripts/build_corpus.py --skip-download
```

The training command used by the workflow is equivalent to:

```sh
./build/cargo train \
  --corpus data/corpus_big.txt --vocab data/bpe.tok \
  --embed 104 --fast 136 --med 168 --slow 144 \
  --steps 60000 --seq-len 48 --batch 2 --lr-milli 1 \
  --ckpt-every 1000 \
  --init build/cargo-model.bin --out build/cargo-model.bin \
  --ids-cache build/corpus.ids
```
