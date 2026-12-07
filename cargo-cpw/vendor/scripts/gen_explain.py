#!/usr/bin/env python3
# Generates the --explain knowledge base for BOTH compilers from one table:
#   - C++ block   -> pasted into truck.cpp before usage()
#   - Truck block -> pasted into self/truck.truck before its driver section
# The emitted texts must render byte-identically; test_explain.sh proves it.

# (code, title, body). Bodies have NO trailing newline; the renderer adds one.
# Avoid double quotes inside bodies (Truck string literals); use ' quotes.
E = [
("E050", "'main' cannot be exported", """\
'main' is the process entry point: the compiler generates the real C main
wrapper around it, so it cannot also be exported under its own name.

Example:

    export ship main() -> int   -- E050: remove 'export'
    ship main() -> int          -- ok"""),
("E001", "unknown type", """\
A type name the compiler does not know was used in a binding, parameter or
record field. Types are lowercase for primitives (int, int32, byte, float,
str, bool, void) and 'ptr<T>' / 'slice<T>' build them up; records must be
declared (or imported) before use.

Example:

    cargo xs: slice<int> = make int[4]   -- ok
    cargo ys: slice<in>   = make int[4]  -- E001: 'in' is a typo"""),

("E002", "binding is missing 'cargo' or 'seal'", """\
Every local binding must say how it relates to its value: 'cargo' for a
mutable binding (and the owner of made/moved heap resources), 'seal' for a
permanent, immutable one.

Example:

    x: int = 5          -- E002
    cargo x: int = 5    -- mutable
    seal y: int = 5     -- immutable"""),

("E003", "parameter is missing 'need' or 'want'", """\
Function parameters must be marked 'need' (required argument) or 'want'
(optional argument with a default).

Example:

    ship add(need a: int, want b: int = 1) -> int {
      deliver a + b
    }"""),

("E004", "type mismatch (expected X, found Y)", """\
The types of an expression and its context do not agree. Read the pair in
the message: the first type is what the position needs, the second is what
the expression produces. Records must match exactly, numbers do not
implicitly mix int/int32/float.

Fixes: make the expression produce the wanted type, or convert explicitly
('convert int(...)', 'convert float(...)', 'convert int32(...)')."""),

("E005", "cannot reassign an immutable binding (seal or parameter)", """\
The binding was declared with 'seal' (or is a parameter) and 'seal'
bindings can never be reassigned. Mutate it with a 'cargo' declaration
instead, or copy it into a new 'cargo' local.

Example:

    seal n: int = 0
    n = n + 1          -- E005
    cargo m: int = 0
    m = m + 1          -- ok"""),

("E006", "call without 'dispatch'", """\
Logistics marks calls explicitly so effectful statements stand out. A call
statement must start with 'dispatch'; bare names are reads of variables.

Example:

    report("hi")          -- E006
    dispatch report("hi") -- ok
    seal n: int = dispatch len(s)   -- ok inside an expression"""),

("E007", "field access on a non-record type", """\
Only records have named fields. The expression before '.' is not a record:
check what the expression actually returns (a slice, a ptr, a str?). Slices
expose .data / .len only when a std helper defines them as records."""),

("E008", "record has no such field", """\
The record type exists, but has no field with this name. The 'help:' line
lists the fields the record actually has. Field names are exact, so check
spelling and case.

Example:

    manifest delivery { cargo product: int = 0 }
    dispatch report(delivery.prod)   -- E008: 'product' exists"""),

("E009", "wrong number of arguments", """\
The call passes a different number of arguments than the ship declares.
The message shows the accepted range: 'N' when all arguments are 'need',
'N..M' when some are optional 'want' parameters with defaults.

Example:

    ship add(need a: int, need b: int) -> int {
      deliver a + b
    }
    dispatch add(1)      -- E009: 'add' takes 2 argument(s), got 1"""),

("E010", "'deliver' does not match the return type", """\
The value delivered does not match what the ship promises with '->', or a
'void' ship delivered a value, or a value-returning ship used a bare
'deliver'. Every path through the body must deliver the promised type.

Example:

    ship one() -> int {
      deliver "1"   -- E010: expected int, found str
    }"""),

("E011", "'break'/'continue' outside of a loop", """\
The classic 'break' and 'continue' only work inside 'loop'. Logistics-style
code loops with 'until' / 'cycle' / 'route' / 'repeat', and its control
words are 'abort' (leave the loop) and 'skip'/'handoff' (next iteration).

Example:

    cycle { abort }          -- ok
    until done { continue }  -- E011: use 'skip' or 'handoff'"""),

("E012", "condition must be bool", """\
Conditions are strictly bool: 'if' and 'loop' conditions take no int, no
pointer and no 'maybe' value. Compare explicitly instead of relying on
truthiness.

Example:

    cargo n: int = 1
    if n { ... }        -- E012
    if n != 0 { ... }   -- ok"""),

("E013", "record literal is missing field(s)", """\
A record literal must set every field of the record exactly once. The
message names the missing field(s); set them in any order.

Example:

    record pair { a: int, b: int }
    seal p: pair = pair { a = 1 }        -- E013: 'b' is missing
    seal q: pair = pair { a = 1, b = 2 } -- ok"""),

("E014", "wrong type for a field in a record literal", """\
One field of a record literal got a value of a different type than the
record declares. The message names the record and the field; convert or
fix the value.

Example:

    record pair { a: int, b: int }
    seal p: pair = pair { a = 1, b = "x" }  -- E014: b wants int"""),

("E015", "name is already declared in an enclosing scope", """\
Logistics has no shadowing: a name may be declared only once per scope.
Reuse the existing binding directly or pick a new name; after the first
declaration it stays in force for the whole scope.

Example:

    cargo i: int = 0
    cargo i: int = 1   -- E015"""),

("E016", "'nothing' used in arithmetic or comparison", """\
A call of a 'void' ship (or another 'nothing' value) was used where a value
is needed. Dispatch the call as a statement instead, or use a ship that
returns something.

Example:

    dispatch log("x")                 -- void call as a statement: ok
    cargo n: int = dispatch log("x")  -- E016: log returns nothing"""),

("E017", "unknown name", """\
No binding, global or record with this name is in scope at this point.
Check the spelling and the import list (names from another file must be
imported). The 'did you mean' hint suggests the closest known name.

Example:

    cargo vlaue: int = 1
    dispatch report(value)   -- E017: did you mean 'vlaue'?"""),

("E018", "unknown function", """\
No ship (function) with this name is declared or imported. Check the
spelling; if it lives in a std module, import that module first. The 'did
you mean' hint suggests the closest known function.

Example:

    import "std/io.truck"
    dispatch prnt("hi")   -- E018: did you mean 'print_int'?"""),

("E019", "name is declared twice", """\
Two globals, two functions, two manifests or two record fields share one
name at the same level. Rename one of them.

Example:

    cargo total: int = 0
    cargo total: int = 1   -- E019: 'total' is declared twice"""),

("E021", "invalid 'convert'", """\
The 'convert T(...)' form exists only for the pairs the language defines
(int<->float, int<->int32, int<->byte and the str helpers in std/str).
Anything else needs an explicit conversion ship.

Example:

    cargo f: float = convert float(3)      -- ok
    cargo b: bool = convert bool(1)        -- E021"""),

("E022", "not a place (cannot take its address or borrow it)", """\
'addr x', writes through '^' and 'transit_mut' borrows need a place: a
variable, a field, an index or a deref, something with storage. Arbitrary
expression results have no storage to point at.

Example:

    cargo n: int = 3
    dispatch setv(addr (n + 1), 5)   -- E022: 'n + 1' is not a place
    dispatch setv(addr n, 5)         -- ok"""),

("E023", "index or deref type error", """\
'^' needs a 'ptr<T>', indexing needs a 'slice<T>' (or str) and the index
must be an int. The message says which of the three failed and what type
appeared instead.

Example:

    cargo xs: slice<int> = make int[4]
    seal n: int = xs^           -- E023: '^' needs a ptr
    seal n: int = xs[0]         -- ok"""),

("E024", "'drop' needs a ptr or slice", """\
'drop x' releases heap storage, so x must be a ptr or a slice (for fat str
values owned by std/str helpers use 'str_drop'). Plain values own no
storage and cannot be dropped.

Example:

    cargo xs: slice<int> = make int[4]
    drop xs      -- ok
    drop 42      -- E024"""),

("E025", "invalid extern declaration", """\
'extern ship' declarations describe C functions: they have no body, their
parameters cannot be 'want' (C has no defaults), and their parameter and
return types must map to C ABI types (int/int32/byte/float, str as a view,
ptr<T>, and plain records for C structs).

Example:

    extern ship strlen(need s: ptr<byte>) -> int   -- ok
    extern ship abs(need x: int = 0) -> int        -- E025: no 'want'"""),

("E026", "import not found or misplaced", """\
'import "path"' must sit at the top level of a file and name a .truck file
that exists relative to the importing file (or under a -I directory).
Check the path spelling. Imports are loaded once per program; duplicate
imports of the same file are shared, not an error.

Example:

    import "std/io.truck"          -- ok
    ship main() -> int { deliver 0 }
    import "std/sys.truck"         -- E026: imports come first"""),

("E028", "use of moved resource", """\
Ownership of this resource was handed over ('transfer x', a move by
assignment, or delivering it out) and the old variable was used anyway.
After a move the source binding is invalid until it holds a new resource;
the 'note:' under the error points at the statement that moved it.

Example:

    cargo a: slice<int> = make int[10]
    cargo b: slice<int> = transfer a
    dispatch report(a.len)   -- E028: 'a' was moved here (see the note)

Fix: use the new owner, or make a plain copy ('cargo alias = a'), since an
alias never invalidates the source."""),

("E029", "use of released resource", """\
'release x' (or an automatic disposal) already freed this resource and the
program used it afterwards. The 'note:' under the error points at the
statement that released it.

Example:

    cargo a: slice<int> = make int[10]
    release a
    dispatch report(a.len)   -- E029: 'a' was released here

Fix: use the resource before releasing it, or make it again."""),

("E030", "invalid transfer or release", """\
Ownership rules narrow who may move or free a resource: globals cannot be
transferred or released (they live for the whole program), borrowed
('transit') parameters are views, not owners, immutable ('seal') resources
cannot move, and a plain copy of an owned resource is an alias (the owner
is the variable the copy came from, named in the message)."""),

("E031", "view outlives its owner", """\
A str/record view built from an owned cargo local's storage escapes the
function (delivered as a str, or stored into a record), but the owner is
disposed of when the function exits, so the view would dangle.

Example:

    ship tag() -> str {
      cargo b: StrBuf = dispatch buf_new()
      dispatch buf_push_str(addr b, "hi")
      deliver dispatch buf_view(addr b)   -- E031: b dies at the brace
    }

Fix: 'deliver dispatch buf_finish(addr b)' finishes the buffer and hands
the str out with its own storage."""),

("E032", "conflicting borrows", """\
Two borrows of the same resource overlap and at least one is exclusive
('transit_mut'): a mutable borrow excludes every other borrow of the same
resource during the call, and an immutable 'transit' may not overlap one.
The same rule holds across 'dispatch ALL' members, which run on threads.

Example:

    dispatch setv(addr xs[0], 1)    -- transit_mut borrow of xs
    dispatch setv(addr xs[1], 2)    -- E032: conflicts with the first"""),

("E033", "release or drop of a borrowed or aliased resource", """\
The variable is not the owner: it is a 'transit' view, or a plain copy of
an owned resource (the message names the owner). Releasing an alias would
free the owner's storage while the owner still holds the cleanup duty.
Release the owner instead, or 'transfer' from it.

Example:

    cargo a: slice<int> = make int[4]
    cargo b: slice<int> = a        -- alias
    release b                      -- E033: release 'a' (the owner)"""),

("E034", "view outlives its warehouse region", """\
Inside 'warehouse temporary { ... }' the compiler frees the region's
resources at the closing brace. A view of such a resource must not leave
the region (stored outside or delivered); it would dangle after the
cleanup. Copy the data out or move the owner with 'transfer'."""),

("E035", "ownership escapes its warehouse region", """\
An owned 'cargo' declared inside a warehouse region must not silently
become the responsibility of code outside it (assigned to a variable whose
region is outer). Move it explicitly with 'transfer x' so the escape is
visible, or declare the destination inside the same region."""),

("E036", "invalid manifest usage", """\
A manifest owns its fields as a unit: single fields cannot be reassigned
or dropped on their own ('drop m.f' is E033, 'm.f = ...' is E036). Replace
the whole manifest, release it, or move one field out permanently with
'transfer m.f' (after which that field is E028 to use).

Example:

    manifest delivery { cargo product: int = 100 }
    delivery.product = 5    -- E036"""),

("E037", "'drop' of compiler-managed storage", """\
This expression is the address of something the generated cleanup already
frees ('buf.ptr', a manifest field's storage, 'addr local'): dropping it
would free the owner's memory a second time. Drop the owner itself
('drop buf') or the whole manifest.

Example:

    cargo b: StrBuf = dispatch buf_new()
    drop b.ptr    -- E037
    drop b        -- ok"""),

("E040", "checklist or group has no requirements", """\
'check ALL / ANY / NONE { }' and every nested group must contain at least
one requirement line: an empty checklist can never meaningfully pass.

Example:

    check ALL { }              -- E040
    check ALL { "ok": true }   -- ok"""),

("E041", "duplicate group name in a checklist", """\
Two nested groups in the same checklist level share one name. Group names
identify their members in the CheckResult failures list, so each name must
be unique per checklist level."""),

("E042", "requirement must be bool", """\
Each requirement of a checklist must evaluate to bool. Like conditions,
requirements accept no ints and no pointers; compare explicitly.

Example:

    check ALL {
      "have items": count      -- E042 if count is int
      "have items": count > 0  -- ok
    }"""),

("E043", "'passed'/'failed' handler misplaced or duplicated", """\
A checklist may have one 'passed' and one 'failed' handler, and every
requirement (and group) must be written BEFORE the handlers, because the
handlers run after the whole checklist is evaluated. Inside a handler,
'result' holds the built-in CheckResult (total, passed, failed, failures)."""),

("E044", "'route' needs a slice or str", """\
The collection after 'route x in' must be a slice<T> or a str (routed as
bytes). Routing over other values has no iteration semantics; build a
slice or iterate with 'until' / 'repeat'.

Example:

    route c in "abc" { ... }        -- ok (c: byte)
    route n in 5 { ... }            -- E044"""),

("E045", "'repeat' count must be int", """\
The count after 'repeat' must be an int. It is evaluated once, before the
first iteration; a negative count traps at runtime.

Example:

    repeat 5 as i { ... }           -- ok
    repeat "5" as i { ... }         -- E045"""),

("E046", "'until' condition must be bool", """\
The condition of an 'until' loop must be bool. 'until' checks before every
iteration and runs while the condition holds; invert the expression for
while-style loops.

Example:

    cargo i: int = 0
    until i >= 5 { i = i + 1 }      -- ok
    until 5 { ... }                 -- E046"""),

("E047", "'dispatch ALL' may only contain dispatch calls", """\
Every member of a 'dispatch ALL' group starts as its own thread, so each
member must be a call ('dispatch f(...)' or a bare call inside the group).
Statements that are not calls cannot run simultaneously.

Example:

    dispatch ALL {
      work(a)            -- ok
      cargo n: int = 1   -- E047
    }"""),

("E048", "dispatch group is empty", """\
A 'dispatch { }' or 'dispatch ALL { }' group must contain at least one
call: an empty group has nothing to run."""),

("E049", "'ANY'/'NONE' are not dispatch policies", """\
'dispatch' has two policies: 'dispatch { }' runs its members one at a time
in order, and 'dispatch ALL { }' starts all of them together on threads
and joins at the closing brace. ALL/ANY/NONE belong to 'check' checklists,
not to dispatch groups."""),
]

CPP_HEAD = """\
// ============================================================================
// --explain: one screen of text per error code (rustc-style). The texts live
// here and in self/truck.truck and must stay byte-identical (test_explain.sh
// compares every code between the two compilers).
// ============================================================================
struct ExplEntry {
  const char* code;
  const char* title;
  const char* body;
};
static const ExplEntry EXPLAIN[] = {
"""

def cpp_parts(body):
    lines = body.split("\n")
    out = []
    for i, ln in enumerate(lines):
        esc = ln.replace("\\", "\\\\").replace('"', '\\"')
        out.append("   \"" + esc + ("\\n\"" if i + 1 < len(lines) else "\""))
    return out

cpp = [CPP_HEAD]
for code, title, body in E:
    cpp.append("  {\"%s\"," % code)
    cpp.append("   \"%s\"," % title.replace("\\", "\\\\").replace('"', '\\"'))
    cpp.extend(cpp_parts(body))
    cpp.append("  },")
cpp.append("};\n")
cpp.append("""\
static std::string explainTitle(const std::string& code) {
  for (const auto& e : EXPLAIN)
    if (code == e.code) return e.title;
  return "";
}
static std::string explainBody(const std::string& code) {
  for (const auto& e : EXPLAIN)
    if (code == e.code) return e.body;
  return "";
}
// 'truck --explain' lists the codes; 'truck --explain E0xx' prints one entry.
static int cmdExplain(const std::string& code) {
  if (code.empty()) {
    std::cout << "truck error codes\\n\\n";
    for (int n = 1; n <= 49; ++n) {
      char buf[8];
      snprintf(buf, sizeof buf, "E%03d", n);
      std::string c(buf), t = explainTitle(c);
      if (!t.empty()) std::cout << "  " << c << "  " << t << "\\n";
    }
    std::cout << "\\nUse --explain E0xx for the full explanation of a code.\\n";
    return 0;
  }
  std::string t = explainTitle(code);
  if (t.empty()) {
    std::cerr << "truck: no explanation for '" << code << "' (--explain lists the codes)\\n";
    return 2;
  }
  std::cout << code << ": " << t << "\\n\\n" << explainBody(code) << "\\n";
  return 0;
}
""")

def truck_esc(s):
    return (s.replace("\\", "\\\\").replace('"', '\\"')
             .replace("\n", "\\n").replace("\t", "\\t"))

t = []
t.append("-- ---------------------------------------------------------------------------")
t.append("-- --explain: the error-code knowledge base. GENERATED FROM THE SAME TEXTS AS")
t.append("-- truck.cpp (scripts/gen_explain.py); both compilers must print byte-identical")
t.append("-- output (test_explain.sh compares every code).")
t.append("-- ---------------------------------------------------------------------------")
t.append("")
t.append("ship explain_title(need code: str) -> str {")
for code, title, _ in E:
    t.append("  check ALL { \"code == %s\": code == \"%s\" passed { deliver \"%s\" } }" % (code, code, title))
t.append("  deliver \"\"")
t.append("}")
t.append("")
t.append("ship explain_body(need code: str) -> str {")
for code, _, body in E:
    t.append("  check ALL { \"code == %s\": code == \"%s\" passed {" % (code, code))
    t.append("    deliver \"%s\"" % truck_esc(body))
    t.append("  } }")
t.append("  deliver \"\"")
t.append("}")
t.append("")
t.append("-- The whole screen for one code: 'E0xx: title' + blank line + body.")
t.append("ship explain_text(need code: str) -> str {")
t.append("  seal t: str = dispatch explain_title(code)")
t.append("  check ALL {")
t.append("    \"title empty\": t == \"\"")
t.append("    passed {")
t.append("      deliver \"\"")
t.append("    }")
t.append("    failed {")
t.append("      seal a: str = dispatch str_concat(code, \": \")")
t.append("      seal b: str = dispatch str_concat(a, t)")
t.append("      dispatch str_drop(a)")
t.append("      seal c: str = dispatch str_concat(b, \"\\n\\n\")")
t.append("      dispatch str_drop(b)")
t.append("      seal d: str = dispatch str_concat(c, dispatch explain_body(code))")
t.append("      dispatch str_drop(c)")
t.append("      deliver d")
t.append("    }")
t.append("  }")
t.append("}")
t.append("")

with open("/tmp/explain.cpp.inc", "w") as f:
    f.write("\n".join(cpp))
with open("/tmp/explain.truck.inc", "w") as f:
    f.write("\n".join(t) + "\n")
print("C++ block:", len("\n".join(cpp)), "bytes -> /tmp/explain.cpp.inc")
print("Truck block:", len("\n".join(t)), "bytes -> /tmp/explain.truck.inc")
print("entries:", len(E))
