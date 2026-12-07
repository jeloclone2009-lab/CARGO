# CARGO training corpus sources

The expanded corpus builder uses Project Gutenberg's machine-readable catalog
through Gutendex and downloads plain-text book files from Project Gutenberg's
high-speed mirror (`gutenberg.pglaf.org`). It does not crawl the main Gutenberg
website for bulk text downloads.

The builder keeps English-language entries that the catalog marks as not
copyrighted and whose listed authors all have a recorded death year no later
than 1950. This conservative filter is intended to reduce copyright risk; it is
not a legal guarantee for translations, editions, unlisted contributors, or
every country. Project Gutenberg itself advises non-US readers to check their
local copyright laws.

The exact files used by a run are recorded in `data/gutenberg_manifest.csv`.
Downloaded raw texts and the generated combined corpus are cached by GitHub
Actions and are intentionally not meant to be committed as a huge dataset.
