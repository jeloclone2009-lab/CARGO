# std/time — clocks, calendar dates, timers and sleep

Spec for the v1.6 time standard library (`std/time.truck`). Written before
implementation, like lvc.MD and lcs.MD. Pure Logistics over libc externs —
no external libraries, no third-party timezone data.

## Motivation

Everything a practical program needs around time was missing: measuring how
long work took (benchmarks, timeouts), sleeping, converting between "seconds
since the epoch" and calendar fields, and formatting timestamps for logs,
JSON and HTTP headers. `std/sdl2.truck` already exposes `sdl_ticks`
(milliseconds since SDL init) as a stop-gap; this module is the real,
portable answer and needs no SDL.

## Scope

- **Clocks** — wall-clock reading (`CLOCK_REALTIME`) and a monotonic clock
  (`CLOCK_MONOTONIC`) with nanosecond resolution, plus whole-epoch-seconds.
- **Timers** — elapsed-time measurement: start a timer, read elapsed
  nanoseconds / microseconds / milliseconds / seconds later. Restartable by
  calling `timer_start()` again.
- **Sleep** — pause the calling thread for milliseconds or nanoseconds.
- **Calendar dates** — convert epoch seconds to broken-down calendar fields
  (UTC or local timezone) and back, name lookups (weekday, month).
- **Formatting** — `date_iso` (log format), `date_iso_utc` (RFC 3339 with
  numeric offset), `date_http` (RFC 9110 IMF-fixdate for HTTP headers).

Out of scope for v1.6 (candidates for later): parsing dates/times from text,
timezone databases beyond libc's own (TZ rules, named zones beyond what
libc resolves), monotonic-raw / CPU clocks, per-process CPU time.

## Non-goals / notes

- No new language features, no new diagnostics: the module only uses
  existing v1.5 Logistics (records, externs, transit, custody) so BOTH
  compilers can compile it unchanged.
- Timezone support comes from libc (`localtime_r` + `tzset`, driven by the
  `TZ` environment variable). DST and historical zone rules are libc's job.
- Leap seconds are not representable (POSIX time, like libc itself): every
  day has exactly 86400 seconds.
- Records are plain value types (no heap storage) — nothing to release.
  Only the `str` results of the formatting ships own memory: release them
  with `str_drop` (or `drop s.ptr`). The weekday/month name results are
  static views into the binary — do NOT `str_drop` those.

## ABI contracts (verified on x86-64 and aarch64 Linux/glibc)

- `struct timespec` is two `i64` (`tv_sec`, `tv_nsec`) → `TimeSpec`.
- `struct tm` is nine `i32` fields (`tm_sec .. tm_isdst`), padded to 8,
  then `tm_gmtoff` (`i64`) and `tm_zone` (ptr) — 56 bytes → `Tm` with the
  same field order; LLVM's natural layout matches glibc's exactly.
- `clockid_t` is `i32`: `CLOCK_REALTIME = 0`, `CLOCK_MONOTONIC = 1`.
- `time_t` is `i64` → passed as `ptr<int>` where C wants `time_t*`.
- glibc's `localtime_r` does not call `tzset()` itself (POSIX allows this),
  so `date_local` calls `tzset()` first — otherwise TZ changes made after
  startup (or after a previous local conversion with a different TZ) would
  be missed.

## API

Clocks:
- `time_now() -> TimeSpec` — wall clock (jumps with the system clock).
- `time_mono() -> TimeSpec` — monotonic clock (never goes backwards).
- `time_epoch() -> int` — whole seconds since 1970-01-01 UTC.

Timers:
- `timer_start() -> Timer` — capture the monotonic clock.
- `timer_ns(t) / timer_us(t) / timer_ms(t) -> int` — elapsed.
- `timer_secs(t) -> float` — elapsed seconds with fraction.

Sleep:
- `sleep_ms(ms) -> void` — negative values return immediately.
- `sleep_ns(ns) -> void` — same, nanosecond granularity.

Calendar:
- `DateTime` — year, month (1..12), day (1..31), hour, minute, second,
  nsec, weekday (0=Sunday..6=Saturday), yday (1..366), gmtoff (seconds east
  of UTC at that instant, from libc).
- `date_utc(epoch_sec, want nsec = 0) -> DateTime` — UTC conversion.
- `date_local(epoch_sec, want nsec = 0) -> DateTime` — local zone (TZ).
- `date_now_utc() / date_now_local() -> DateTime`.
- `date_days(year, month, day) -> int` — days since 1970-01-01
  (Howard Hinnant's days_from_civil; correct for negative years too —
  all divisions happen on non-negative operands, so C truncation is safe).
- `date_epoch(dt) -> int` — whole seconds; inverse of `date_utc` when
  `dt.nsec` is ignored: `date_epoch(date_utc(x)) == x` for every x.
- `date_weekday_name(dt) -> str` — static view, no drop.
- `date_month_name(dt) -> str` — static view, no drop.

Formatting (all three return owned strings — `str_drop` them):
- `date_iso(dt) -> str` — `YYYY-MM-DD HH:MM:SS` (dt's own fields).
- `date_iso_utc(dt) -> str` — `YYYY-MM-DDTHH:MM:SSZ` or
  `...+HH:MM` / `...-HH:MM` from `dt.gmtoff` (RFC 3339).
- `date_http(dt) -> str` — `Sat, 05 Dec 2026 14:30:00 GMT` (RFC 9110
  IMF-fixdate; pass UTC fields, e.g. `date_now_utc()`).

## Examples

    import "std/io.truck"
    import "std/time.truck"

    -- measure work
    seal t: Timer = dispatch timer_start()
    ...work...
    dispatch report("took ")
    dispatch print_int(dispatch timer_ms(t))
    dispatch report(" ms\n")

    -- timestamps
    seal dt: DateTime = dispatch date_now_utc()
    seal stamp: str = dispatch date_iso(dt)
    dispatch report(stamp)
    dispatch report("\n")
    dispatch str_drop(stamp)

    -- HTTP header
    seal h: str = dispatch date_http(dispatch date_now_utc())
    -- "Host: example.com\r\nDate: " + h + "\r\n"
    dispatch str_drop(h)

    -- sleep 250 ms
    dispatch sleep_ms(250)

## Tests

`tests/time/` — deterministic programs (fixed epochs, bounded timing
assertions), run against both compilers by `test_time.sh`:

- fixed epochs → exact UTC fields and names (1970-01-01 is a Thursday,
  yday 1; 2000-02-29 exists and is a Tuesday; 2100 is not a leap year)
- `date_epoch(date_utc(x)) == x` over positive and negative offsets
- monotonic clock strictly increases; timers measure a real sleep
- `sleep_ms` sleeps at least the requested time (upper bound for CI slack)
- local == UTC under `TZ=UTC` (set by the test script)
- formatting exactness for all three formatters (owned strs, dropped)
