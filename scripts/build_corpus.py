#!/usr/bin/env python3
"""Build a larger CARGO corpus from Project Gutenberg's public catalog.

The catalog is queried through Gutendex. Book text is downloaded from the
Project Gutenberg high-speed mirror, not the main Gutenberg web server.
Existing downloads are reused, so the Actions cache makes later runs cheap.

Examples:
    python3 scripts/build_corpus.py
    python3 scripts/build_corpus.py --max-books 1000 --target-mb 256
    python3 scripts/build_corpus.py --skip-download
"""
from __future__ import annotations

import argparse
import csv
import json
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "data"
RAW = DATA / "raw"
OUT = DATA / "corpus_big.txt"
OLD = DATA / "corpus.txt"
MANIFEST = DATA / "gutenberg_manifest.csv"

# These are the original seed books. Keep them in the expanded dataset.
SEED_BOOKS = {
    1342: "Pride and Prejudice",
    2701: "Moby Dick",
    1661: "The Adventures of Sherlock Holmes",
    84: "Frankenstein",
    74: "Treasure Island",
    35: "The Time Machine",
    11: "Alice's Adventures in Wonderland",
    345: "Dracula",
    76: "Adventures of Huckleberry Finn",
    1400: "Great Expectations",
    5200: "Metamorphosis",
    43: "Dr Jekyll and Mr Hyde",
    1260: "Jane Eyre",
    174: "The Picture of Dorian Gray",
}

CATALOG_URL = (
    "https://gutendex.com/books/?languages=en&copyright=false"
    "&mime_type=text%2Fplain&sort=popular"
)
MIRROR_ROOT = "https://gutenberg.pglaf.org"
USER_AGENT = "CARGO-CPW-corpus-builder/1.0 (educational research project)"
START = re.compile(
    r"\*\*\*\s*START OF (?:THE|THIS) PROJECT GUTENBERG EBOOK.*?\*\*\*",
    re.IGNORECASE | re.DOTALL,
)
END = re.compile(
    r"\*\*\*\s*END OF (?:THE|THIS) PROJECT GUTENBERG EBOOK.*?\*\*\*",
    re.IGNORECASE | re.DOTALL,
)


def request_bytes(url: str, *, timeout: int = 60, retries: int = 3) -> bytes:
    """Fetch a URL with a descriptive user-agent and bounded retries."""
    last_error: Exception | None = None
    for attempt in range(retries):
        req = urllib.request.Request(
            url,
            headers={
                "User-Agent": USER_AGENT,
                "Accept": "application/json,text/plain,*/*",
            },
        )
        try:
            with urllib.request.urlopen(req, timeout=timeout) as response:
                return response.read()
        except (urllib.error.URLError, TimeoutError, OSError) as exc:
            last_error = exc
            if attempt + 1 < retries:
                time.sleep(2 ** attempt)
    raise RuntimeError(f"download failed after {retries} attempts: {url}: {last_error}")


def clean(text: str) -> str:
    """Remove Gutenberg boilerplate and normalise whitespace."""
    text = text.replace("\ufeff", "").replace("\r\n", "\n").replace("\r", "\n")
    start = START.search(text)
    if start:
        text = text[start.end():]
    end = END.search(text)
    if end:
        text = text[:end.start()]
    text = re.sub(r"\n{3,}", "\n\n", text)
    text = re.sub(r"[ \t]+\n", "\n", text)
    return text.strip()


def author_is_conservative_public_domain(book: dict[str, Any], death_cutoff: int) -> bool:
    """Keep English books whose catalog marks them not copyrighted and whose
    listed authors all died no later than the configured cutoff.

    This is intentionally conservative, but it is not a legal guarantee for
    every jurisdiction, translation, edition, or unlisted contributor.
    """
    if book.get("copyright") is not False:
        return False
    authors = book.get("authors") or []
    contributors = authors + (book.get("translators") or []) + (book.get("editors") or [])
    if not authors:
        return False
    for person in contributors:
        death_year = person.get("death_year")
        if not isinstance(death_year, int) or death_year > death_cutoff:
            return False
    return "en" in (book.get("languages") or [])


def text_mirror_url(book: dict[str, Any]) -> str | None:
    formats = book.get("formats") or {}
    candidates = [
        (mime, url)
        for mime, url in formats.items()
        if mime.lower().startswith("text/plain") and isinstance(url, str)
    ]
    if not candidates:
        return None

    # Prefer UTF-8 plain text when it is offered.
    candidates.sort(key=lambda item: ("utf-8" not in item[0].lower(), item[0]))
    source_url = candidates[0][1]
    parsed = urllib.parse.urlsplit(source_url)
    if parsed.scheme not in {"http", "https"} or not parsed.path:
        return None

    # Preserve the official catalog's file path but use PG's high-speed mirror.
    return urllib.parse.urlunsplit(("https", "gutenberg.pglaf.org", parsed.path, parsed.query, ""))


def raw_book_files() -> list[Path]:
    return sorted(RAW.glob("pg[0-9]*.txt"), key=lambda p: int(p.stem[2:]))


def load_existing_manifest() -> dict[int, dict[str, str]]:
    known: dict[int, dict[str, str]] = {}
    if not MANIFEST.exists():
        return known
    try:
        with MANIFEST.open("r", encoding="utf-8", newline="") as stream:
            for row in csv.DictReader(stream):
                try:
                    known[int(row["id"])] = row
                except (KeyError, TypeError, ValueError):
                    continue
    except OSError:
        pass
    return known


def download_seed_books(args: argparse.Namespace) -> dict[int, dict[str, str]]:
    """Ensure the original 14-book starter set exists on a fresh runner."""
    RAW.mkdir(parents=True, exist_ok=True)
    manifest = load_existing_manifest()
    for book_id, title in SEED_BOOKS.items():
        destination = RAW / f"pg{book_id}.txt"
        if destination.exists() or len(raw_book_files()) >= args.max_books:
            continue
        url = f"{MIRROR_ROOT}/cache/epub/{book_id}/pg{book_id}.txt"
        if args.delay > 0:
            time.sleep(args.delay)
        try:
            body = request_bytes(url, timeout=90)
        except RuntimeError as exc:
            print(f"seed {book_id} unavailable: {exc}", file=sys.stderr, flush=True)
            continue
        probe = body[:512].lstrip().lower()
        if len(body) < 1024 or probe.startswith((b"<!doctype html", b"<html")):
            print(f"seed {book_id} unavailable: response is not a text file", flush=True)
            continue
        destination.write_bytes(body)
        manifest[book_id] = {
            "id": str(book_id),
            "title": title,
            "authors": "Original CARGO seed set",
            "download_bytes": str(len(body)),
            "source": url,
        }
        print(f"seed {book_id}: {title} ({len(body):,} bytes)", flush=True)
    return manifest


def download_more(args: argparse.Namespace) -> dict[int, dict[str, str]]:
    """Download until the raw-text count or byte target is reached."""
    RAW.mkdir(parents=True, exist_ok=True)
    manifest = load_existing_manifest()
    known_files = {int(path.stem[2:]): path for path in raw_book_files()}
    total_bytes = sum(path.stat().st_size for path in known_files.values())

    print(
        f"cached books: {len(known_files):,}; raw text: {total_bytes / (1024 * 1024):.1f} MiB",
        flush=True,
    )

    if args.skip_download:
        print("download disabled (--skip-download)", flush=True)
        return manifest

    if len(known_files) >= args.max_books or total_bytes >= args.target_mb * 1024 * 1024:
        print("dataset target already reached; reusing cached texts", flush=True)
        return manifest

    next_url: str | None = CATALOG_URL
    page_count = 0
    newly_downloaded = 0
    failed_downloads = 0

    while next_url and page_count < args.max_catalog_pages:
        payload = json.loads(request_bytes(next_url).decode("utf-8"))
        page_count += 1
        results = payload.get("results") or []
        if not results:
            break

        for book in results:
            if len(known_files) >= args.max_books:
                break
            if total_bytes >= args.target_mb * 1024 * 1024:
                break

            book_id = book.get("id")
            if not isinstance(book_id, int) or book_id in known_files:
                continue
            if not author_is_conservative_public_domain(book, args.max_author_death):
                continue

            url = text_mirror_url(book)
            if not url:
                continue

            if args.delay > 0:
                time.sleep(args.delay)
            try:
                body = request_bytes(url, timeout=90)
            except RuntimeError as exc:
                failed_downloads += 1
                print(f"skip {book_id}: {exc}", file=sys.stderr, flush=True)
                if failed_downloads >= args.max_failed_downloads:
                    raise RuntimeError("too many failed book downloads; stopping safely")
                continue

            # Reject mirror error pages and tiny/non-text responses.
            probe = body[:512].lstrip().lower()
            if len(body) < 1024 or probe.startswith((b"<!doctype html", b"<html")):
                print(f"skip {book_id}: response is not a usable text file", flush=True)
                continue

            destination = RAW / f"pg{book_id}.txt"
            destination.write_bytes(body)
            known_files[book_id] = destination
            total_bytes += len(body)
            newly_downloaded += 1

            authors = "; ".join(
                str(author.get("name", "")) for author in (book.get("authors") or [])
            )
            manifest[book_id] = {
                "id": str(book_id),
                "title": str(book.get("title", "")),
                "authors": authors,
                "download_bytes": str(len(body)),
                "source": url,
            }
            print(
                f"{book_id:>6}  {book.get('title', 'Untitled')[:58]:<58} "
                f"{len(body):>10,} bytes  "
                f"({len(known_files):,}/{args.max_books:,} books, "
                f"{total_bytes / (1024 * 1024):.1f}/{args.target_mb} MiB)",
                flush=True,
            )

        if len(known_files) >= args.max_books or total_bytes >= args.target_mb * 1024 * 1024:
            break
        next_url = payload.get("next")

    print(
        f"catalog pages: {page_count}; new books: {newly_downloaded}; "
        f"total books: {len(known_files)}; raw bytes: {total_bytes:,}",
        flush=True,
    )
    return manifest


def select_raw_files(files: list[Path], max_books: int, target_mb: int) -> list[Path]:
    """Select a deterministic subset that respects the requested corpus caps."""
    selected: list[Path] = []
    total_bytes = 0
    target_bytes = target_mb * 1024 * 1024
    for path in files:
        if len(selected) >= max_books or total_bytes >= target_bytes:
            break
        file_size = path.stat().st_size
        if selected and total_bytes + file_size > target_bytes:
            continue
        selected.append(path)
        total_bytes += file_size
    return selected


def write_manifest(manifest: dict[int, dict[str, str]], files: list[Path]) -> None:
    rows: list[dict[str, str]] = []
    for path in files:
        book_id = int(path.stem[2:])
        row = manifest.get(book_id, {})
        rows.append(
            {
                "id": str(book_id),
                "title": row.get("title", SEED_BOOKS.get(book_id, "Cached Gutenberg text")),
                "authors": row.get("authors", ""),
                "download_bytes": str(path.stat().st_size),
                "source": row.get("source", f"{MIRROR_ROOT}/cache/epub/{book_id}/"),
            }
        )
    with MANIFEST.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(
            stream,
            fieldnames=["id", "title", "authors", "download_bytes", "source"],
        )
        writer.writeheader()
        writer.writerows(rows)


def build_corpus(files: list[Path]) -> tuple[int, int]:
    """Clean each downloaded book and stream it into the combined corpus."""
    DATA.mkdir(parents=True, exist_ok=True)
    total_chars = 0
    total_bytes = 0
    wrote_any = False

    with OUT.open("w", encoding="utf-8", newline="\n") as output:
        for path in files:
            try:
                body = clean(path.read_text(encoding="utf-8", errors="replace"))
            except OSError as exc:
                print(f"skip unreadable file {path.name}: {exc}", file=sys.stderr)
                continue
            if not body:
                continue
            if wrote_any:
                output.write("\n\n")
            output.write(body)
            total_chars += len(body)
            total_bytes += len(body.encode("utf-8"))
            wrote_any = True

        if OLD.exists():
            old = OLD.read_text(encoding="utf-8", errors="replace").strip()
            if old:
                if wrote_any:
                    output.write("\n\n")
                output.write(old)
                total_chars += len(old)
                total_bytes += len(old.encode("utf-8"))
                wrote_any = True

        output.write("\n")

    return total_chars, total_bytes


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--max-books", type=int, default=1000,
                        help="maximum total Gutenberg text files to keep (default: 1000)")
    parser.add_argument("--target-mb", type=int, default=256,
                        help="stop downloading at this raw-text size in MiB (default: 256)")
    parser.add_argument("--max-author-death", type=int, default=1950,
                        help="include only books whose listed authors died by this year")
    parser.add_argument("--delay", type=float, default=1.0,
                        help="seconds between mirror downloads (default: 1.0)")
    parser.add_argument("--max-catalog-pages", type=int, default=60,
                        help="safety limit for Gutendex catalog pages")
    parser.add_argument("--max-failed-downloads", type=int, default=30,
                        help="stop after this many failed text downloads")
    parser.add_argument("--skip-download", action="store_true",
                        help="build from existing data/raw files without network access")
    args = parser.parse_args()
    if args.max_books < 1 or args.target_mb < 1 or args.max_catalog_pages < 1:
        parser.error("max-books, target-mb, and max-catalog-pages must be positive")
    if args.delay < 0 or args.max_failed_downloads < 1:
        parser.error("delay must be non-negative and max-failed-downloads positive")
    return args


def main() -> None:
    args = parse_args()
    RAW.mkdir(parents=True, exist_ok=True)

    # Preserve the original curated seed set if any seed files are missing.
    # The archive already contains these files, while fresh GitHub clones can
    # download them through the normal catalog selection below.
    for book_id, title in SEED_BOOKS.items():
        path = RAW / f"pg{book_id}.txt"
        if not path.exists():
            print(f"seed missing: {book_id} {title} (will be filled by catalog if eligible)")

    manifest = load_existing_manifest()
    if not args.skip_download:
        manifest.update(download_seed_books(args))
        write_manifest(manifest, raw_book_files())
    manifest.update(download_more(args))
    available_files = raw_book_files()
    files = select_raw_files(available_files, args.max_books, args.target_mb)
    write_manifest(manifest, files)
    chars, size = build_corpus(files)

    print(f"\nmanifest: {MANIFEST}")
    print(f"available cached books: {len(available_files):,}")
    print(f"selected books: {len(files):,}")
    print(f"wrote {OUT}: {size:,} UTF-8 bytes ({size / (1024 * 1024):.1f} MiB), {chars:,} characters")
    if size == 0:
        raise SystemExit("corpus is empty; no training data was produced")


if __name__ == "__main__":
    main()
