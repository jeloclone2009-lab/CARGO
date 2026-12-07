#!/bin/sh
# Network + HTML stdlib tests:
#   1. unit fixtures against a local HTTP server (GET / POST / redirect /
#      chunked / headers) — needs no internet
#   2. the same unit program under the heapcheck preload: every allocation
#      released (sockets + http + html paths; TLS and SDL keep internal
#      caches, so they are exercised by the live checks below instead)
#   3. live checks against the real internet when available (plain HTTP
#      through raw sockets, HTTPS through libcurl)
cd "$(dirname "$0")"

fail=0

./truck tests/net_unit.truck -I. -o /tmp/truck_net_unit || { echo "net: compile failed"; exit 1; }

python3 tests/fixture_server.py 8091 &
SRV=$!
sleep 1

/tmp/truck_net_unit "http://127.0.0.1:8091" > /tmp/truck_net_out.txt 2>&1
rc=$?
cat /tmp/truck_net_out.txt
grep -q "net_unit fails=0" /tmp/truck_net_out.txt || { echo "net: unit fixtures FAILED"; fail=1; }
[ "$rc" = 0 ] || { echo "net: unit exit $rc"; fail=1; }

# heap balance of the same program
if command -v gcc >/dev/null 2>&1; then
  gcc -O2 -shared -fPIC tests/heapcheck.c -o /tmp/truck_heapcheck.so -ldl 2>/dev/null \
    && LD_PRELOAD=/tmp/truck_heapcheck.so /tmp/truck_net_unit "http://127.0.0.1:8091" > /tmp/truck_net_heap.txt 2>&1
  line=$(grep '^HEAPCHECK' /tmp/truck_net_heap.txt | tail -1)
  a=$(echo "$line" | sed 's/.*calloc=\([0-9]*\).*/\1/')
  ma=$(echo "$line" | sed 's/.*malloc=\([0-9]*\).*/\1/')
  fr=$(echo "$line" | sed 's/.*free=\([0-9]*\).*/\1/')
  # every Logistics allocation (calloc) must be released; a small number of
  # surviving mallocs is glibc's own NSS/getaddrinfo caching (measured with
  # the same shim on a pure-C getaddrinfo program)
  noise=$((ma - fr))
  [ "$noise" -lt 0 ] && noise=0
  if [ -z "$line" ] || [ "$a" != "$fr" ] || [ "$noise" -gt 40 ]; then
    echo "net: heap imbalance: $line"; fail=1
  fi
fi

kill $SRV 2>/dev/null

# live checks (skipped when the sandbox has no internet)
if curl -s --max-time 10 -o /dev/null http://example.com/ 2>/dev/null; then
  cat > /tmp/truck_net_live.truck <<'EOF'
import "std/http.truck"
import "std/io.truck"

ship main() -> int {
  seal r: HttpResp = dispatch http_get("http://example.com/")
  check ALL {
    "http status": r.status != 200
    passed {
      dispatch eprint("live http failed\n")
      deliver 1
    }
  }
  seal p: int = dispatch str_find(r.body, "example")
  check ALL {
    "http body": p < 0
    passed {
      dispatch eprint("live http body wrong\n")
      deliver 1
    }
  }
  seal w: str = dispatch resp_header(r, "content-type")
  dispatch report("live http ok status=200 bytes=")
  dispatch print_int(r.body.len)
  dispatch report(" ct=")
  dispatch report(w)
  dispatch report("\n")
  dispatch str_drop(w)
  dispatch net_resp_drop(r)
  deliver 0
}
EOF
  ./truck /tmp/truck_net_live.truck -I. -o /tmp/truck_net_live || fail=1
  /tmp/truck_net_live || fail=1

  cat > /tmp/truck_net_tls.truck <<'EOF'
import "std/web.truck"
import "std/io.truck"

ship main() -> int {
  seal r: HttpResp = dispatch web_get("https://example.com/")
  check ALL {
    "https status": r.status != 200
    passed {
      dispatch eprint("live https failed\n")
      deliver 1
    }
  }
  seal p: int = dispatch str_find(r.body, "example")
  check ALL {
    "https body": p < 0
    passed {
      dispatch eprint("live https body wrong\n")
      deliver 1
    }
  }
  dispatch report("live https ok status=")
  dispatch print_int(r.status)
  dispatch report(" via=")
  dispatch report(r.via)
  dispatch report("\n")
  dispatch net_resp_drop(r)
  deliver 0
}
EOF
  ./truck /tmp/truck_net_tls.truck -I. -lcurl -o /tmp/truck_net_tls || fail=1
  /tmp/truck_net_tls || fail=1
else
  echo "net: no internet, live checks skipped"
fi

# html unit suite (pure parsing, no server)
./truck tests/html_unit.truck -I. -o /tmp/truck_html_unit || { echo "html: compile failed"; exit 1; }
/tmp/truck_html_unit > /tmp/truck_html_out.txt 2>&1
hrc=$?
cat /tmp/truck_html_out.txt
grep -q "html tests done, fails=0" /tmp/truck_html_out.txt || { echo "html: unit FAILED"; fail=1; }
[ "$hrc" = 0 ] || { echo "html: unit exit $hrc"; fail=1; }

[ "$fail" = 0 ] && echo "net+html: all tests passed" || { echo "net+html: FAILURES"; exit 1; }
