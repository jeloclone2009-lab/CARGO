// truck.cpp — seed compiler for the Logistics language (v1.1)
//
//   .truck sources -> Boxes (lexer + parser) -> AST -> Sema (type checker)
//                  -> LLVM IR (IRBuilder) -> LLVM optimizer -> object -> exe
//
// Targets LLVM 17+ (opaque pointers).

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <unistd.h>

#include "llvm/Config/llvm-config.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Passes/OptimizationLevel.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Target/TargetOptions.h"
#include "llvm/TargetParser/Host.h"

namespace ll = llvm;
namespace fs = std::filesystem;

// ============================================================================
// Diagnostics
// ============================================================================

struct Pos {
  int line = 1, col = 1, file = 0;
};
struct Diag {
  std::string code;  // E001..E049, or "syntax"
  Pos pos;
  std::string msg;
  std::string help;      // "help:" hint printed after the computed helps
  bool hasNote = false;  // secondary span: "note:" line with its own location
  Pos notePos;
  std::string note;
};
struct CompileError {
  Diag d;
};
[[noreturn]] static void fail(const std::string& code, Pos p, const std::string& msg) {
  throw CompileError{{code, p, msg}};
}
[[noreturn]] static void failHelp(const std::string& code, Pos p, const std::string& msg,
                                  const std::string& help) {
  CompileError e{{code, p, msg}};
  e.d.help = help;
  throw e;
}
[[noreturn]] static void failNote(const std::string& code, Pos p, const std::string& msg,
                                  const std::string& note, Pos notePos) {
  CompileError e{{code, p, msg}};
  e.d.hasNote = true;
  e.d.note = note;
  e.d.notePos = notePos;
  throw e;
}
[[noreturn]] static void failFull(const std::string& code, Pos p, const std::string& msg,
                                  const std::string& help, const std::string& note, Pos notePos) {
  CompileError e{{code, p, msg}};
  e.d.help = help;
  e.d.hasNote = true;
  e.d.note = note;
  e.d.notePos = notePos;
  throw e;
}

// ============================================================================
// Types
// ============================================================================

struct Ty {
  enum K {
    Int, Int32, Byte, Float, Str, Bool, Void, Nothing, Rec, Ptr, Slice,
    // v1.7 numeric foundation: explicit widths. Aliases (same type object,
    // interchangeable, no conversions): int64 == int, uint8 == byte,
    // float64 == float.
    Int8, Int16, Uint16, Uint32, Uint64, Float32,
    Arr  // fixed-size array: el = element type, n = element count
  } k = Void;
  std::string rec;
  std::shared_ptr<const Ty> el;  // Ptr / Slice / Arr element
  long long n = 0;               // Arr element count
  static Ty of(K k) {
    Ty t;
    t.k = k;
    return t;
  }
  static Ty ptrTo(const Ty& e) {
    Ty t;
    t.k = Ptr;
    t.el = std::make_shared<const Ty>(e);
    return t;
  }
  static Ty sliceOf(const Ty& e) {
    Ty t;
    t.k = Slice;
    t.el = std::make_shared<const Ty>(e);
    return t;
  }
  static Ty arrayOf(const Ty& e, long long cnt) {
    Ty t;
    t.k = Arr;
    t.el = std::make_shared<const Ty>(e);
    t.n = cnt;
    return t;
  }
  const Ty& elem() const { return *el; }
  bool operator==(const Ty& o) const {
    if (k != o.k || rec != o.rec || n != o.n) return false;
    if (k == Ptr || k == Slice || k == Arr) return *el == *o.el;
    return true;
  }
  bool operator!=(const Ty& o) const { return !(*this == o); }
  std::string str() const {
    switch (k) {
      case Int: return "int";
      case Int32: return "int32";
      case Byte: return "byte";
      case Float: return "float";
      case Str: return "str";
      case Bool: return "bool";
      case Void: return "void";
      case Nothing: return "nothing";
      case Rec: return rec;
      case Ptr: return "ptr<" + el->str() + ">";
      case Slice: return "slice<" + el->str() + ">";
      case Int8: return "int8";
      case Int16: return "int16";
      case Uint16: return "uint16";
      case Uint32: return "uint32";
      case Uint64: return "uint64";
      case Float32: return "float32";
      case Arr: return "array<" + el->str() + ", " + std::to_string(n) + ">";
    }
    return "?";
  }
  bool isInteger() const {
    return k == Int || k == Int32 || k == Byte || k == Int8 || k == Int16 ||
           k == Uint16 || k == Uint32 || k == Uint64;
  }
  bool isFloat() const { return k == Float || k == Float32; }
  bool isNum() const { return isInteger() || isFloat(); }
  bool isUnsigned() const { return k == Byte || k == Uint16 || k == Uint32 || k == Uint64; }
  unsigned width() const {  // integer bit width (undefined for non-integers)
    switch (k) {
      case Int8: case Byte: return 8;
      case Int16: case Uint16: return 16;
      case Int32: case Uint32: return 32;
      default: return 64;
    }
  }
};

// ============================================================================
// Lexer
// ============================================================================

enum class T {
  End, Ident, Int, Int32Lit, Float, Str, Char,
  KwCargo, KwSeal, KwRecord, KwShip, KwDispatch, KwNeed, KwWant, KwDeliver,
  KwIf, KwElse, KwLoop, KwBreak, KwContinue, KwTrue, KwFalse, KwNothing,
  KwAnd, KwOr, KwNot,
  KwExtern, KwImport, KwMake, KwDrop, KwAddr, KwConvert, KwNowhere,
  KwCheck, KwAll, KwAny, KwNone, KwGroup, KwPassed, KwFailed,
  KwRoute, KwRepeat, KwUntil, KwCycle, KwSkip, KwAbort, KwHandoff,
  KwTransit, KwTransitMut, KwTransfer, KwRelease, KwManifest, KwWarehouse,
  KwBand, KwBor, KwBxor, KwBnot, KwShl, KwShr, KwExport,
  Assign, Colon, Arrow, LBrace, RBrace, LParen, RParen, LBracket, RBracket,
  Comma, Dot, Caret,
  Plus, Minus, Star, Slash, Percent,
  EqEq, NotEq, Lt, Gt, Le, Ge
};

struct Token {
  T k;
  std::string s;
  Pos pos;
  int64_t i = 0;
  double f = 0;
};

static std::vector<Token> lex(const std::string& src, int fileId) {
  static const std::map<std::string, T> kw = {
      {"cargo", T::KwCargo},   {"seal", T::KwSeal},         {"record", T::KwRecord},
      {"ship", T::KwShip},     {"dispatch", T::KwDispatch}, {"need", T::KwNeed},
      {"want", T::KwWant},     {"deliver", T::KwDeliver},   {"if", T::KwIf},
      {"else", T::KwElse},     {"loop", T::KwLoop},         {"break", T::KwBreak},
      {"continue", T::KwContinue}, {"true", T::KwTrue},     {"false", T::KwFalse},
      {"nothing", T::KwNothing}, {"and", T::KwAnd},         {"or", T::KwOr},
      {"not", T::KwNot},       {"extern", T::KwExtern},     {"import", T::KwImport},
      {"make", T::KwMake},     {"drop", T::KwDrop},         {"addr", T::KwAddr},
      {"convert", T::KwConvert}, {"nowhere", T::KwNowhere},
      {"check", T::KwCheck},   {"ALL", T::KwAll},           {"ANY", T::KwAny},
      {"NONE", T::KwNone},     {"group", T::KwGroup},       {"passed", T::KwPassed},
      {"failed", T::KwFailed}, {"route", T::KwRoute},       {"repeat", T::KwRepeat},
      {"until", T::KwUntil},   {"cycle", T::KwCycle},       {"skip", T::KwSkip},
      {"abort", T::KwAbort},   {"handoff", T::KwHandoff},
      {"transit", T::KwTransit}, {"transit_mut", T::KwTransitMut},
      {"transfer", T::KwTransfer}, {"release", T::KwRelease},
      {"manifest", T::KwManifest}, {"warehouse", T::KwWarehouse},
      {"band", T::KwBand}, {"bor", T::KwBor}, {"bxor", T::KwBxor},
      {"bnot", T::KwBnot}, {"shl", T::KwShl}, {"shr", T::KwShr},
      {"export", T::KwExport}};
  std::vector<Token> out;
  size_t i = 0;
  int line = 1, col = 1;
  auto adv = [&]() {
    if (src[i] == '\n') {
      line++;
      col = 1;
    } else {
      col++;
    }
    i++;
  };
  auto isDig = [&](size_t j) { return j < src.size() && src[j] >= '0' && src[j] <= '9'; };
  auto push = [&](T k, int n, const char* text, Pos p) {
    for (int j = 0; j < n; j++) adv();
    out.push_back(Token{k, text, p});
  };
  // escape after a backslash; returns the byte value (cursor is ON the escape letter)
  auto escape = [&](Pos at) -> char {
    switch (src[i]) {
      case '"': return '"';
      case '\'': return '\'';
      case '\\': return '\\';
      case 'n': return '\n';
      case 'r': return '\r';
      case 't': return '\t';
      case '0': return '\0';
      default: fail("syntax", at, "unknown escape sequence");
    }
  };

  while (i < src.size()) {
    char c = src[i];
    Pos p{line, col, fileId};
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      adv();
      continue;
    }
    if (c == '-' && i + 1 < src.size() && src[i + 1] == '-') {  // comment
      while (i < src.size() && src[i] != '\n') adv();
      continue;
    }
    if (std::isalpha((unsigned char)c) || c == '_') {
      std::string s;
      while (i < src.size() && (std::isalnum((unsigned char)src[i]) || src[i] == '_')) {
        s += src[i];
        adv();
      }
      auto it = kw.find(s);
      out.push_back(Token{it == kw.end() ? T::Ident : it->second, s, p});
      continue;
    }
    if (isDig(i)) {
      std::string s;
      while (isDig(i)) {
        s += src[i];
        adv();
      }
      if (i < src.size() && src[i] == '.' && isDig(i + 1)) {
        s += '.';
        adv();
        while (isDig(i)) {
          s += src[i];
          adv();
        }
        Token t{T::Float, s, p};
        t.f = std::strtod(s.c_str(), nullptr);
        out.push_back(t);
      } else {
        uint64_t v = 0;
        for (char d : s) {
          uint64_t dv = (uint64_t)(d - '0');
          if (v > (9223372036854775807ULL - dv) / 10) fail("syntax", p, "integer literal too large");
          v = v * 10 + dv;
        }
        bool i32 = i + 2 < src.size() + 0 && src.compare(i, 3, "i32") == 0 &&
                   !(i + 3 < src.size() && (std::isalnum((unsigned char)src[i + 3]) || src[i + 3] == '_'));
        if (i32) {
          if (v > 2147483647ULL) fail("syntax", p, "int32 literal too large");
          adv(); adv(); adv();
          Token t{T::Int32Lit, s + "i32", p};
          t.i = (int64_t)v;
          out.push_back(t);
        } else {
          Token t{T::Int, s, p};
          t.i = (int64_t)v;
          out.push_back(t);
        }
      }
      continue;
    }
    if (c == '"') {
      adv();
      std::string s;
      for (;;) {
        if (i >= src.size() || src[i] == '\n') fail("syntax", p, "unterminated string literal");
        char ch = src[i];
        if (ch == '"') {
          adv();
          break;
        }
        if (ch == '\\') {
          adv();
          if (i >= src.size()) fail("syntax", p, "unterminated string literal");
          s += escape(Pos{line, col, fileId});
          adv();
        } else {
          s += ch;
          adv();
        }
      }
      out.push_back(Token{T::Str, s, p});
      continue;
    }
    if (c == '\'') {
      adv();
      if (i >= src.size() || src[i] == '\n') fail("syntax", p, "unterminated char literal");
      unsigned char v;
      if (src[i] == '\\') {
        adv();
        if (i >= src.size()) fail("syntax", p, "unterminated char literal");
        v = (unsigned char)escape(Pos{line, col, fileId});
        adv();
      } else {
        if ((unsigned char)src[i] >= 0x80) fail("syntax", p, "char literal must be a single ASCII byte");
        v = (unsigned char)src[i];
        adv();
      }
      if (i >= src.size() || src[i] != '\'') fail("syntax", p, "char literal must be one character: 'A'");
      adv();
      Token t{T::Char, "'", p};
      t.i = v;
      out.push_back(t);
      continue;
    }
    auto two = [&](char n) { return i + 1 < src.size() && src[i + 1] == n; };
    switch (c) {
      case '=': two('=') ? push(T::EqEq, 2, "==", p) : push(T::Assign, 1, "=", p); break;
      case '!':
        if (!two('=')) fail("syntax", p, "unexpected '!' (did you mean '!=' or 'not'?)");
        push(T::NotEq, 2, "!=", p);
        break;
      case '<': two('=') ? push(T::Le, 2, "<=", p) : push(T::Lt, 1, "<", p); break;
      case '>': two('=') ? push(T::Ge, 2, ">=", p) : push(T::Gt, 1, ">", p); break;
      case '-': two('>') ? push(T::Arrow, 2, "->", p) : push(T::Minus, 1, "-", p); break;
      case ':': push(T::Colon, 1, ":", p); break;
      case '{': push(T::LBrace, 1, "{", p); break;
      case '}': push(T::RBrace, 1, "}", p); break;
      case '(': push(T::LParen, 1, "(", p); break;
      case ')': push(T::RParen, 1, ")", p); break;
      case '[': push(T::LBracket, 1, "[", p); break;
      case ']': push(T::RBracket, 1, "]", p); break;
      case ',': push(T::Comma, 1, ",", p); break;
      case '.': push(T::Dot, 1, ".", p); break;
      case '^': push(T::Caret, 1, "^", p); break;
      case '+': push(T::Plus, 1, "+", p); break;
      case '*': push(T::Star, 1, "*", p); break;
      case '/': push(T::Slash, 1, "/", p); break;
      case '%': push(T::Percent, 1, "%", p); break;
      default: fail("syntax", p, std::string("unexpected character '") + c + "'");
    }
  }
  out.push_back(Token{T::End, "", Pos{line, col, fileId}});
  return out;
}

// ============================================================================
// AST
// ============================================================================

struct TypeRef {
  std::string name;
  Pos pos;
  std::vector<TypeRef> args;  // ptr<T> / slice<T> / array<T, N>
  long long n = 0;            // array element count
  bool transit = false;       // transit<T> — borrowed parameter type
  bool transitMut = false;    // transit_mut<T> — exclusive mutable borrow
};

struct Expr;
struct Stmt;
using ExprP = std::unique_ptr<Expr>;
using StmtP = std::unique_ptr<Stmt>;

struct Expr {
  enum Kind {
    IntLit, Int32Lit, CharLit, FloatLit, StrLit, BoolLit, NothingLit, NowhereLit,
    Ident, Unary, Binary, Field, Index, Deref, Call, Init, Convert, Make, Transfer,
    ArrayLit
  } kind;
  Pos pos;
  Ty ty;                          // filled by Sema
  int64_t ival = 0;               // Int / Int32 / Char / Bool literals
  double fval = 0;
  std::string sval;               // StrLit text / Ident / field / callee / record name
  std::string op;                 // Unary / Binary operator text
  std::vector<ExprP> args;        // operands, call args, init values, base (args[0]), index (args[1])
  std::vector<std::string> fields;  // Init
  std::vector<Pos> fieldPos;
  TypeRef tr;                     // Convert / Make target type
  Ty target;                      // resolved tr
  std::string aliasOf;            // Ident: this name is a plain copy (alias) of that owner
  std::string field;              // Transfer: moved field ('transfer m.f'); empty = whole variable
  std::string borrow;             // Sema: owner variable whose memory this view aliases ("" = none)
  std::string moveRoot;           // Sema: name whose cleanup duty this expression moves out (deliver/assign)
  Expr(Kind k, Pos p) : kind(k), pos(p) {}
};

struct Stmt;

// One requirement of a checklist. A plain requirement has isGroup == false and
// an expression; a group has isGroup == true, its own policy and nested reqs.
struct CheckReq {
  bool isGroup = false;
  std::string name;
  int policy = 0;  // 0 ALL, 1 ANY, 2 NONE (groups only)
  ExprP expr;
  std::vector<CheckReq> group;
  Pos pos;
};

struct Stmt {
  enum Kind {
    Bind, Deliver, If, Loop, Break, Continue, Assign, Drop, ExprS,
    Check, Route, Repeat, Until, Cycle, Skip, Abort, Handoff,
    Release, Warehouse, Manifest, Group
  } kind;
  Pos pos;
  bool isSeal = false, hasElse = false, hasPassed = false;
  std::string name;
  std::string name2;                // route: index variable (empty if none); repeat: loop variable
  TypeRef tr;
  Ty ty;
  ExprP e1;
  ExprP lhs;
  std::vector<StmtP> body, elseBody;
  std::vector<CheckReq> reqs;       // Check: direct requirements / groups in order
  int policy = 0;                   // Check policy
  Stmt(Kind k, Pos p) : kind(k), pos(p) {}
};

struct Param {
  bool want = false;
  bool transit = false;
  bool transitMut = false;
  std::string name;
  TypeRef tr;
  Ty ty;
  ExprP def;
  Pos pos;
};

struct FnDecl {
  std::string name;
  std::vector<Param> params;
  TypeRef ret;
  Ty retTy;
  std::vector<StmtP> body;
  bool isExtern = false;
  bool isExport = false;   // 'export ship' — addressable at runtime by its plain name (dlsym)
  Pos pos;
};

struct RecDecl {
  std::string name;
  std::vector<std::pair<std::string, TypeRef>> fields;
  Pos pos;
};

struct Program {
  std::vector<RecDecl> recs;
  std::vector<FnDecl> fns;
  std::vector<StmtP> globals;
};

static ExprP mkE(Expr::Kind k, Pos p) { return std::make_unique<Expr>(k, p); }
static StmtP mkS(Stmt::Kind k, Pos p) { return std::make_unique<Stmt>(k, p); }

// ============================================================================
// Boxes — parser
// ============================================================================

class Boxes {
 public:
  Boxes(std::vector<Token> toks, std::set<std::string> records)
      : t(std::move(toks)), recNames(std::move(records)) {}

  // every syntax error is recorded and the parser resynchronizes at the next
  // token that starts its own line (col == 1), so one compile reports several
  // errors; Sema/CodeGen never run on a failed parse
  std::vector<Diag> errs;
  bool failed = false;

  Program parse() {
    Program P;
    while (!at(T::End)) {
      switch (cur().k) {
        case T::KwRecord: P.recs.push_back(parseRecord()); break;
        case T::KwShip: P.fns.push_back(parseFn()); break;
        case T::KwExtern: P.fns.push_back(parseExtern()); break;
        case T::KwExport: {
          take();
          FnDecl f = parseFn();
          f.isExport = true;
          P.fns.push_back(std::move(f));
          break;
        }
        case T::KwCargo:
        case T::KwSeal: P.globals.push_back(parseBind()); break;
        case T::KwImport:  // resolved by the loader; consume here
          take();
          expect(T::Str, "an import path string");
          break;
        case T::Ident:
          if (peek().k == T::Colon) {
            bfail("E002", cur().pos, "binding is missing 'cargo' or 'seal'");
            break;
          }
          bfail("syntax", cur().pos,
                "expected 'record', 'ship', 'extern', 'import', 'cargo' or 'seal' at top level, found " +
                    describe(cur()));
          break;
        default:
          bfail("syntax", cur().pos,
                "expected 'record', 'ship', 'extern', 'import', 'cargo' or 'seal' at top level, found " +
                    describe(cur()));
          break;
      }
    }
    return P;
  }

 private:
  std::vector<Token> t;
  size_t p = 0;
  int noInit = 0;  // >0 inside if/loop conditions: 'Name {' is a block, not a record init
  std::set<std::string> recNames;

  const Token& cur() const { return t[p]; }
  const Token& peek(size_t n = 1) const { return t[std::min(p + n, t.size() - 1)]; }
  bool at(T k) const { return cur().k == k; }
  Token take() {
    Token x = t[p];
    if (p + 1 < t.size()) p++;
    return x;
  }
  bool accept(T k) {
    if (at(k)) {
      take();
      return true;
    }
    return false;
  }
  static std::string describe(const Token& k) {
    if (k.k == T::End) return "end of file";
    if (k.k == T::Str) return "string literal";
    return "'" + k.s + "'";
  }
  Token expect(T k, const std::string& what) {
    Token x = cur();
    if (x.k == k) {
      take();
      return x;
    }
    bfail("syntax", x.pos, "expected " + what + ", found " + describe(x));
    return x;
  }

  // record the error and resynchronize: first token strictly after p that
  // starts its own line, else END (never moves backward, always terminates)
  void bfail(const std::string& code, Pos at, const std::string& msg) {
    errs.push_back(Diag{code, at, msg});
    failed = true;
    size_t sync = t.size() - 1;
    for (size_t k = p + 1; k < t.size(); ++k) {
      if (t[k].pos.col == 1) {
        sync = k;
        break;
      }
    }
    p = sync;
  }

  TypeRef parseType() {
    if (at(T::KwTransit)) {
      take();
      TypeRef t = parseType();
      t.transit = true;
      return t;
    }
    if (at(T::KwTransitMut)) {
      take();
      TypeRef t = parseType();
      t.transitMut = true;
      return t;
    }
    if (at(T::KwNothing)) {
      Token x = take();
      return TypeRef{x.s, x.pos, {}};
    }
    Token x = expect(T::Ident, "a type");
    TypeRef tr{x.s, x.pos, {}};
    if (x.s == "ptr" || x.s == "slice") {
      expect(T::Lt, "'<' (write " + x.s + "<T>)");
      tr.args.push_back(parseType());
      if (at(T::Ge)) {  // 'ptr<byte>=' lexed as '>='; split it
        t[p].k = T::Assign;
        t[p].s = "=";
        t[p].pos.col++;
      } else {
        expect(T::Gt, "'>'");
      }
    } else if (x.s == "array") {
      // array<T, N> — element type and compile-time count
      expect(T::Lt, "'<' (write array<T, N>)");
      tr.args.push_back(parseType());
      expect(T::Comma, "',' (write array<T, N>)");
      Token cnt = expect(T::Int, "an element count (array<T, N>)");
      tr.n = cnt.i;
      if (at(T::Ge)) {  // 'array<int32,4>=' lexed as '>='; split it
        t[p].k = T::Assign;
        t[p].s = "=";
        t[p].pos.col++;
      } else {
        expect(T::Gt, "'>'");
      }
    }
    return tr;
  }

  static bool isKw(const Token& t) { return t.k >= T::KwCargo && t.k <= T::KwShr; }

  RecDecl parseRecord() {
    RecDecl r;
    r.pos = take().pos;
    r.name = expect(T::Ident, "record name").s;
    expect(T::LBrace, "'{'");
    while (!at(T::RBrace)) {
      Token f = cur();
      if (f.k != T::Ident && !isKw(f)) bfail("syntax", f.pos, "expected field name, found " + describe(f));
      take();
      expect(T::Colon, "':'");
      r.fields.push_back({f.s, parseType()});
      if (!accept(T::Comma)) break;
    }
    expect(T::RBrace, "'}'");
    return r;
  }

  StmtP parseBind() {
    Token kw = take();
    auto s = mkS(Stmt::Bind, kw.pos);
    s->isSeal = kw.k == T::KwSeal;
    s->name = expect(T::Ident, "binding name").s;
    expect(T::Colon, "':' and a type (every declaration states its type)");
    s->tr = parseType();
    expect(T::Assign, "'='");
    s->e1 = parseExpr();
    return s;
  }

  FnDecl parseExtern() {
    FnDecl f;
    f.isExtern = true;
    f.pos = take().pos;
    expect(T::KwShip, "'ship' after 'extern'");
    f.name = expect(T::Ident, "function name").s;
    expect(T::LParen, "'('");
    if (!at(T::RParen)) {
      do {
        Param pr;
        pr.pos = cur().pos;
        if (at(T::Ident)) bfail("E003", cur().pos, "parameter is missing 'need'");
        if (at(T::KwWant)) bfail("E025", cur().pos, "extern functions cannot have 'want' parameters");
        expect(T::KwNeed, "'need'");
        pr.name = expect(T::Ident, "parameter name").s;
        expect(T::Colon, "':'");
        pr.tr = parseType();
        pr.transit = pr.tr.transit;
        pr.transitMut = pr.tr.transitMut;
        f.params.push_back(std::move(pr));
      } while (accept(T::Comma));
    }
    expect(T::RParen, "')'");
    expect(T::Arrow, "'->' and a return type");
    f.ret = parseType();
    if (at(T::LBrace)) bfail("E025", cur().pos, "extern functions have no body");
    return f;
  }

  FnDecl parseFn() {
    FnDecl f;
    f.pos = take().pos;
    f.name = expect(T::Ident, "function name").s;
    expect(T::LParen, "'('");
    bool seenWant = false;
    if (!at(T::RParen)) {
      do {
        Param pr;
        pr.pos = cur().pos;
        if (at(T::Ident)) bfail("E003", cur().pos, "parameter is missing 'need' or 'want'");
        if (accept(T::KwNeed)) {
          if (seenWant) bfail("syntax", pr.pos, "'need' parameters must come before 'want' parameters");
          pr.want = false;
        } else if (accept(T::KwWant)) {
          pr.want = true;
          seenWant = true;
        } else {
          bfail("syntax", cur().pos, "expected 'need' or 'want', found " + describe(cur()));
        }
        pr.name = expect(T::Ident, "parameter name").s;
        expect(T::Colon, "':'");
        pr.tr = parseType();
        pr.transit = pr.tr.transit;
        pr.transitMut = pr.tr.transitMut;
        if (pr.want) {
          expect(T::Assign, "'=' and a default value");
          pr.def = parseExpr();
        }
        f.params.push_back(std::move(pr));
      } while (accept(T::Comma));
    }
    expect(T::RParen, "')'");
    expect(T::Arrow, "'->' and a return type");
    f.ret = parseType();
    f.body = parseBlock();
    return f;
  }

  std::vector<StmtP> parseBlock() {
    expect(T::LBrace, "'{'");
    std::vector<StmtP> v;
    while (!at(T::RBrace)) {
      if (at(T::End)) {
        bfail("syntax", cur().pos, "unexpected end of file, missing '}'");
        break;
      }
      v.push_back(parseStmt());
    }
    take();
    return v;
  }

  // Members of a dispatch group: a bare `f(args)` means `dispatch f(args)`
  // (the group already says "dispatch"); the explicit form and, in a
  // sequential group, any other statement are accepted as well.
  StmtP parseGroupMember() {
    Pos sp = cur().pos;
    if (at(T::Ident) && peek().k == T::LParen) {
      Token n = take();
      take();  // '('
      auto e = mkE(Expr::Call, n.pos);
      e->sval = n.s;
      int save = noInit;
      noInit = 0;
      if (!at(T::RParen)) {
        do {
          e->args.push_back(parseExpr());
        } while (accept(T::Comma));
      }
      noInit = save;
      expect(T::RParen, "')'");
      auto s = mkS(Stmt::ExprS, sp);
      s->e1 = std::move(e);
      return s;
    }
    return parseStmt();
  }

  std::vector<StmtP> parseGroupBlock() {
    expect(T::LBrace, "'{'");
    std::vector<StmtP> v;
    while (!at(T::RBrace)) {
      if (at(T::End)) {
        bfail("syntax", cur().pos, "unexpected end of file, missing '}'");
        break;
      }
      v.push_back(parseGroupMember());
    }
    take();
    return v;
  }

  bool startsExpr(const Token& k) const {
    switch (k.k) {
      case T::Ident: case T::Int: case T::Int32Lit: case T::Float: case T::Str: case T::Char:
      case T::KwTrue: case T::KwFalse: case T::KwNothing: case T::KwNowhere: case T::KwDispatch:
      case T::KwConvert: case T::KwMake: case T::KwAddr: case T::LParen: case T::Minus:
      case T::KwNot: case T::LBracket: return true;
      default: return false;
    }
  }

  StmtP parseStmt() {
    Pos sp = cur().pos;
    switch (cur().k) {
      case T::KwCargo:
      case T::KwSeal: return parseBind();
      case T::KwDeliver: {
        Token d = take();
        auto s = mkS(Stmt::Deliver, sp);
        // A value follows only if an expression starts on the same line as 'deliver'.
        if (startsExpr(cur()) && cur().pos.line == d.pos.line) s->e1 = parseExpr();
        return s;
      }
      case T::KwDrop: {
        take();
        auto s = mkS(Stmt::Drop, sp);
        s->e1 = parseExpr();
        return s;
      }
      case T::KwImport: {  // imports are resolved by the loader
        bfail("E026", sp, "'import' is only allowed at top level");
        auto s = mkS(Stmt::ExprS, sp);
        return s;
      }
      case T::KwIf: {
        take();
        auto s = mkS(Stmt::If, sp);
        noInit++;
        s->e1 = parseExpr();
        noInit--;
        s->body = parseBlock();
        if (accept(T::KwElse)) {
          s->hasElse = true;
          s->elseBody = parseBlock();
        }
        return s;
      }
      case T::KwLoop: {
        take();
        auto s = mkS(Stmt::Loop, sp);
        if (!at(T::LBrace)) {
          noInit++;
          s->e1 = parseExpr();
          noInit--;
        }
        s->body = parseBlock();
        return s;
      }
      case T::KwBreak: take(); return mkS(Stmt::Break, sp);
      case T::KwContinue: take(); return mkS(Stmt::Continue, sp);
      case T::KwCheck: return parseCheck(sp);
      case T::KwRoute: return parseRoute(sp);
      case T::KwRepeat: return parseRepeat(sp);
      case T::KwUntil: return parseUntil(sp);
      case T::KwCycle: return parseCycle(sp);
      case T::KwSkip: take(); return mkS(Stmt::Skip, sp);
      case T::KwAbort: take(); return mkS(Stmt::Abort, sp);
      case T::KwHandoff: take(); return mkS(Stmt::Handoff, sp);
      case T::KwRelease: {
        take();
        auto s = mkS(Stmt::Release, sp);
        s->e1 = parseExpr();
        return s;
      }
      case T::KwDispatch: {
        // dispatch { ... }      one at a time
        // dispatch ALL { ... }  simultaneous
        if (peek().k == T::LBrace || (peek().k == T::KwAll && peek(2).k == T::LBrace)) {
          take();
          auto s = mkS(Stmt::Group, sp);
          if (accept(T::KwAll)) s->policy = 1;
          s->body = parseGroupBlock();
          return s;
        }
        if ((peek().k == T::KwAny || peek().k == T::KwNone) && peek(2).k == T::LBrace) {
          take();  // 'dispatch'
          auto s = mkS(Stmt::Group, sp);
          s->policy = take().k == T::KwAny ? 2 : 3;  // rejected by Sema (E049)
          s->body = parseGroupBlock();
          return s;
        }
        break;
      }
      case T::KwWarehouse: {
        take();
        auto s = mkS(Stmt::Warehouse, sp);
        s->name = expect(T::Ident, "warehouse name").s;
        s->body = parseBlock();
        return s;
      }
      case T::KwManifest: {
        take();
        auto s = mkS(Stmt::Manifest, sp);
        s->name = expect(T::Ident, "manifest name").s;
        s->body = parseBlock();
        return s;
      }
      default: break;
    }
    if (at(T::Ident) && peek().k == T::Colon) {
      bfail("E002", sp, "binding is missing 'cargo' or 'seal'");
      auto s = mkS(Stmt::ExprS, sp);
      return s;
    }

    ExprP e = parseExpr();
    if (at(T::Assign)) {
      Token eq = take();
      if (!isLvalue(*e)) bfail("syntax", eq.pos, "invalid assignment target");
      auto s = mkS(Stmt::Assign, sp);
      s->lhs = std::move(e);
      s->e1 = parseExpr();
      return s;
    }
    auto s = mkS(Stmt::ExprS, sp);
    s->e1 = std::move(e);
    return s;
  }

  static bool isLvalue(const Expr& e) {
    if (e.kind == Expr::Ident) return true;
    if (e.kind == Expr::Field || e.kind == Expr::Index || e.kind == Expr::Deref)
      return isLvalue(*e.args[0]);
    return false;
  }

  // ---- LVC: checklists and loops ----

  int parsePolicy(const std::string& what) {
    if (accept(T::KwAll)) return 0;
    if (accept(T::KwAny)) return 1;
    if (accept(T::KwNone)) return 2;
    bfail("syntax", cur().pos,
          "expected 'ALL', 'ANY' or 'NONE' after " + what + ", found " + describe(cur()));
    return 0;
  }

  // Parse one requirement or group into `out`; false when the current token
  // starts neither (the caller handles handlers / '}' / errors).
  bool parseReqItem(CheckReq& out) {
    if (at(T::Str)) {
      out.isGroup = false;
      out.pos = cur().pos;
      out.name = cur().s;
      take();
      expect(T::Colon, "':' after the requirement name");
      noInit++;
      out.expr = parseExpr();
      noInit--;
      return true;
    }
    if (at(T::KwGroup)) {
      out.isGroup = true;
      out.pos = cur().pos;
      take();
      out.name = expect(T::Ident, "group name").s;
      out.policy = parsePolicy("group '" + out.name + "'");
      expect(T::LBrace, "'{'");
      while (!at(T::RBrace)) {
        if (at(T::End)) {
          bfail("syntax", cur().pos, "unexpected end of file, missing '}'");
          break;
        }
        CheckReq sub;
        if (!parseReqItem(sub)) {
          bfail("syntax", cur().pos,
                "expected a requirement name (string) or 'group' in group '" + out.name +
                    "', found " + describe(cur()));
          break;
        }
        out.group.push_back(std::move(sub));
      }
      take();
      return true;
    }
    return false;
  }

  StmtP parseCheck(Pos sp) {
    take();  // 'check'
    auto s = mkS(Stmt::Check, sp);
    s->policy = parsePolicy("'check'");
    expect(T::LBrace, "'{'");
    bool handlerSeen = false;
    while (!at(T::RBrace)) {
      if (at(T::End)) {
        bfail("syntax", cur().pos, "unexpected end of file, missing '}'");
        break;
      }
      if (at(T::KwPassed)) {
        if (handlerSeen && s->hasPassed)
          bfail("E043", cur().pos, "duplicate 'passed' handler in checklist");
        handlerSeen = true;
        take();
        s->hasPassed = true;
        s->body = parseBlock();
        continue;
      }
      if (at(T::KwFailed)) {
        if (handlerSeen && s->hasElse)
          bfail("E043", cur().pos, "duplicate 'failed' handler in checklist");
        handlerSeen = true;
        take();
        s->hasElse = true;
        s->elseBody = parseBlock();
        continue;
      }
      if (handlerSeen) {
        bfail("E043", cur().pos, "requirements must come before 'passed' and 'failed' handlers");
        break;
      }
      CheckReq r;
      if (!parseReqItem(r)) {
        bfail("syntax", cur().pos,
              "expected a requirement name (string), 'group', 'passed' or 'failed', found " +
                  describe(cur()));
        break;
      }
      s->reqs.push_back(std::move(r));
    }
    take();  // '}'
    return s;
  }

  StmtP parseRoute(Pos sp) {
    take();  // 'route'
    auto s = mkS(Stmt::Route, sp);
    s->name = expect(T::Ident, "item variable").s;
    if (accept(T::Comma)) {
      s->name2 = s->name;  // first name is the index
      s->name = expect(T::Ident, "item variable").s;
    }
    if (!(at(T::Ident) && cur().s == "in"))
      bfail("syntax", cur().pos, "expected 'in' after the route variable, found " + describe(cur()));
    else
      take();
    noInit++;
    s->e1 = parseExpr();
    noInit--;
    s->body = parseBlock();
    return s;
  }

  StmtP parseRepeat(Pos sp) {
    take();  // 'repeat'
    auto s = mkS(Stmt::Repeat, sp);
    noInit++;
    s->e1 = parseExpr();
    noInit--;
    if (at(T::Ident) && cur().s == "as") {
      take();
      s->name2 = expect(T::Ident, "iteration variable").s;
    }
    s->body = parseBlock();
    return s;
  }

  StmtP parseUntil(Pos sp) {
    take();  // 'until'
    auto s = mkS(Stmt::Until, sp);
    noInit++;
    s->e1 = parseExpr();
    noInit--;
    s->body = parseBlock();
    return s;
  }

  StmtP parseCycle(Pos sp) {
    take();  // 'cycle'
    auto s = mkS(Stmt::Cycle, sp);
    s->body = parseBlock();
    return s;
  }

  // ---- expressions: precedence climbing, mirrors the BNF ----
  ExprP parseExpr() { return parseBin(0); }

  ExprP parseBin(size_t lvl) {
    // Precedence, loosest to tightest: or, and, bor, bxor, band, == !=,
    // < > <= >=, shl shr, + -, * / % (bitwise words bind looser than
    // equality on purpose: 'a == 1 band b == 2' is (a==1) band (b==2)).
    static const std::vector<std::vector<T>> L = {
        {T::KwOr},
        {T::KwAnd},
        {T::KwBor},
        {T::KwBxor},
        {T::KwBand},
        {T::EqEq, T::NotEq},
        {T::Lt, T::Gt, T::Le, T::Ge},
        {T::KwShl, T::KwShr},
        {T::Plus, T::Minus},
        {T::Star, T::Slash, T::Percent}};
    if (lvl == L.size()) return parseUnary();
    ExprP l = parseBin(lvl + 1);
    for (;;) {
      bool m = false;
      for (T k : L[lvl])
        if (at(k)) {
          m = true;
          break;
        }
      if (!m) break;
      Token op = take();
      ExprP r = parseBin(lvl + 1);
      auto e = mkE(Expr::Binary, op.pos);
      e->op = op.s;
      e->args.push_back(std::move(l));
      e->args.push_back(std::move(r));
      l = std::move(e);
    }
    return l;
  }

  ExprP parseUnary() {
    if (at(T::KwNot) || at(T::Minus) || at(T::KwAddr) || at(T::KwBnot)) {
      Token op = take();
      auto e = mkE(Expr::Unary, op.pos);
      e->op = op.s;
      e->args.push_back(parseUnary());
      return e;
    }
    return parsePostfix();
  }

  ExprP parsePostfix() {
    ExprP e = parsePrimary();
    for (;;) {
      if (at(T::Dot)) {
        take();
        Token f = cur();
        if (f.k != T::Ident && !isKw(f)) {
          expect(T::Ident, "field name");
          break;
        }
        take();
        auto n = mkE(Expr::Field, f.pos);
        n->sval = f.s;
        n->args.push_back(std::move(e));
        e = std::move(n);
      } else if (at(T::LBracket)) {
        Token lb = take();
        int save = noInit;
        noInit = 0;
        auto n = mkE(Expr::Index, lb.pos);
        n->args.push_back(std::move(e));
        n->args.push_back(parseExpr());
        noInit = save;
        expect(T::RBracket, "']'");
        e = std::move(n);
      } else if (at(T::Caret)) {
        Token c = take();
        auto n = mkE(Expr::Deref, c.pos);
        n->args.push_back(std::move(e));
        e = std::move(n);
      } else {
        break;
      }
    }
    return e;
  }

  ExprP parsePrimary() {
    const Token& k = cur();
    switch (k.k) {
      case T::Int: {
        auto e = mkE(Expr::IntLit, k.pos);
        e->ival = k.i;
        take();
        return e;
      }
      case T::Int32Lit: {
        auto e = mkE(Expr::Int32Lit, k.pos);
        e->ival = k.i;
        take();
        return e;
      }
      case T::Char: {
        auto e = mkE(Expr::CharLit, k.pos);
        e->ival = k.i;
        take();
        return e;
      }
      case T::Float: {
        auto e = mkE(Expr::FloatLit, k.pos);
        e->fval = k.f;
        e->sval = k.s;
        take();
        return e;
      }
      case T::Str: {
        auto e = mkE(Expr::StrLit, k.pos);
        e->sval = k.s;
        take();
        return e;
      }
      case T::KwTrue:
      case T::KwFalse: {
        auto e = mkE(Expr::BoolLit, k.pos);
        e->ival = k.k == T::KwTrue;
        take();
        return e;
      }
      case T::KwNothing: {
        auto e = mkE(Expr::NothingLit, k.pos);
        take();
        return e;
      }
      case T::KwNowhere: {
        auto e = mkE(Expr::NowhereLit, k.pos);
        take();
        return e;
      }
      case T::LBracket: {  // array literal [e0, e1, ...]
        take();
        auto e = mkE(Expr::ArrayLit, k.pos);
        int save = noInit;
        noInit = 0;
        if (!at(T::RBracket)) {
          do {
            e->args.push_back(parseExpr());
          } while (accept(T::Comma));
        }
        noInit = save;
        expect(T::RBracket, "']'");
        return e;
      }
      case T::LParen: {
        take();
        int save = noInit;
        noInit = 0;
        ExprP e = parseExpr();
        noInit = save;
        expect(T::RParen, "')'");
        return e;
      }
      case T::KwTransfer: {
        Token t = take();
        auto e = mkE(Expr::Transfer, t.pos);
        Token n = expect(T::Ident, "a variable after 'transfer'");
        e->sval = n.s;
        // 'transfer m.f': moving one field out of a manifest / transfer-owned record
        if (accept(T::Dot)) {
          Token f = cur();
          if (f.k != T::Ident && !isKw(f)) expect(T::Ident, "a field name after 'transfer <name>.'");
          take();
          e->field = f.s;
        }
        return e;
      }
      case T::KwConvert: {
        Token c = take();
        auto e = mkE(Expr::Convert, c.pos);
        if (at(T::Lt)) {  // convert<T>(expr) — bracketed form for ptr/slice/array targets
          take();
          e->tr = parseType();
          if (at(T::Ge)) {
            t[p].k = T::Assign;
            t[p].s = "=";
            t[p].pos.col++;
          } else {
            expect(T::Gt, "'>' after the convert type");
          }
        } else {
          e->tr = parseType();
        }
        expect(T::LParen, "'(' after the convert type");
        int save = noInit;
        noInit = 0;
        e->args.push_back(parseExpr());
        noInit = save;
        expect(T::RParen, "')'");
        return e;
      }
      case T::KwMake: {
        Token m = take();
        auto e = mkE(Expr::Make, m.pos);
        e->tr = parseType();
        if (at(T::LBracket)) {
          take();
          int save = noInit;
          noInit = 0;
          e->args.push_back(parseExpr());
          noInit = save;
          expect(T::RBracket, "']'");
        }
        return e;
      }
      case T::KwDispatch: {
        Token d = take();
        Token n = expect(T::Ident, "function name");
        expect(T::LParen, "'('");
        auto e = mkE(Expr::Call, d.pos);
        e->sval = n.s;
        int save = noInit;
        noInit = 0;
        if (!at(T::RParen)) {
          do {
            e->args.push_back(parseExpr());
          } while (accept(T::Comma));
        }
        noInit = save;
        expect(T::RParen, "')'");
        return e;
      }
      case T::Ident: {
        if (peek().k == T::LParen) {
          bfail("E006", k.pos, "call to '" + k.s + "' without dispatch (write 'dispatch " + k.s + "(...)')");
          auto e = mkE(Expr::Ident, k.pos);
          return e;
        }
        if (peek().k == T::LBrace && noInit == 0 && recNames.count(k.s)) return parseInit();
        auto e = mkE(Expr::Ident, k.pos);
        e->sval = k.s;
        take();
        return e;
      }
      default:
        bfail("syntax", k.pos, "expected an expression, found " + describe(k));
        return mkE(Expr::Ident, k.pos);
    }
  }

  ExprP parseInit() {
    Token n = take();
    expect(T::LBrace, "'{'");
    auto e = mkE(Expr::Init, n.pos);
    e->sval = n.s;
    int save = noInit;
    noInit = 0;
    while (!at(T::RBrace)) {
      Token f = cur();
      if (f.k != T::Ident && !isKw(f)) {
        expect(T::Ident, "field name");
        break;
      }
      take();
      expect(T::Assign, "'='");
      e->fields.push_back(f.s);
      e->fieldPos.push_back(f.pos);
      e->args.push_back(parseExpr());
      if (!accept(T::Comma)) break;
    }
    noInit = save;
    expect(T::RBrace, "'}'");
    return e;
  }
};

// ============================================================================
// Loader — resolves imports, parses every file once
// ============================================================================

class Loader {
 public:
  std::vector<std::string> files;  // index == Pos::file
  std::vector<std::string> srcs;   // raw source of every file (diagnostics snippets)
  std::vector<std::string> incDirs;
  std::vector<Diag> parseDiags;  // all syntax errors from all files, visit order

  Program loadAll(const std::string& root) {
    scan(root, Pos{});
    Program all;
    std::vector<char> done(files.size(), 0);
    std::function<void(int)> visit = [&](int id) {
      if (done[id]) return;
      done[id] = 1;
      for (size_t k = 0; k < deps[id].size(); ++k) visit(deps[id][k]);
      Boxes bx(toks[id], recNames);
      Program p = bx.parse();
      for (auto& e : bx.errs) parseDiags.push_back(e);
      for (auto& r : p.recs) all.recs.push_back(std::move(r));
      for (auto& f : p.fns) all.fns.push_back(std::move(f));
      for (auto& g : p.globals) all.globals.push_back(std::move(g));
    };
    visit(0);
    return all;
  }

 private:
  std::vector<std::vector<Token>> toks;
  std::vector<std::vector<int>> deps;
  std::map<std::string, int> byCanon;
  std::set<std::string> recNames = {"str"};

  std::string resolve(const std::string& from, const std::string& rel, Pos at) {
    fs::path cand = fs::path(from).parent_path() / rel;
    if (fs::exists(cand)) return cand.string();
    for (auto& d : incDirs) {
      fs::path c2 = fs::path(d) / rel;
      if (fs::exists(c2)) return c2.string();
    }
    fail("E026", at, "cannot find import '" + rel + "'");
  }

  int scan(const std::string& path, Pos at) {
    std::error_code ec;
    std::string canon = fs::weakly_canonical(path, ec).string();
    if (ec) canon = path;
    auto it = byCanon.find(canon);
    if (it != byCanon.end()) return it->second;
    std::ifstream f(path, std::ios::binary);
    if (!f) fail("E026", at, "cannot open '" + path + "'");
    int id = (int)files.size();
    byCanon[canon] = id;
    files.push_back(path);
    toks.emplace_back();
    deps.emplace_back();
    std::stringstream ss;
    ss << f.rdbuf();
    srcs.push_back(ss.str());
    std::vector<Token> t = lex(srcs.back(), id);
    for (size_t i = 0; i + 1 < t.size(); ++i) {
      if (t[i].k == T::KwRecord && t[i + 1].k == T::Ident) recNames.insert(t[i + 1].s);
      if (t[i].k == T::KwImport) {
        if (t[i + 1].k != T::Str) fail("syntax", t[i + 1].pos, "expected a path string after 'import'");
        std::string dep = resolve(path, t[i + 1].s, t[i + 1].pos);
        int d = scan(dep, t[i + 1].pos);
        deps[id].push_back(d);
      }
    }
    toks[id] = std::move(t);
    return id;
  }
};

// ============================================================================
// Sema — type checker
// ============================================================================

struct RecInfo {
  std::vector<std::pair<std::string, Ty>> fields;
  Pos pos;
};
struct FnInfo {
  FnDecl* decl = nullptr;
  Ty ret;
  size_t nneed = 0;
};
struct VarInfo {
  Ty ty;
  bool seal = false;
  int order = 0;
  int custody = 0;  // 0 plain, 1 owned, 2 moved, 3 released, 4 borrowed
  bool heap = false;
  bool transit = false;
  bool transitMut = false;
  std::string aliasOf;   // non-empty: a plain copy (alias) of this owned local/global
  int depth = 0;         // scope depth at declaration (0 = global or parameter)
  int region = 0;        // warehouse nesting level at declaration
  std::set<std::string> movedFields;  // unit-owned record: fields moved out by 'transfer m.f'
  std::map<std::string, Pos> movedFieldPos;  // where each moved-out field was transferred
  Pos declPos;      // declaration site ("was declared here" notes)
  Pos movePos;      // where ownership was handed over ("was moved here" notes)
  Pos releasePos;   // where the resource was released ("was released here" notes)
};

static bool hasBreak(const std::vector<StmtP>& v) {
  for (auto& s : v) {
    if (s->kind == Stmt::Break || s->kind == Stmt::Abort) return true;
    if (s->kind == Stmt::If && (hasBreak(s->body) || hasBreak(s->elseBody))) return true;
    if (s->kind == Stmt::Check && (hasBreak(s->body) || hasBreak(s->elseBody))) return true;
    if ((s->kind == Stmt::Warehouse || s->kind == Stmt::Manifest || (s->kind == Stmt::Group && s->policy == 0)) && hasBreak(s->body)) return true;
  }
  return false;
}
static bool terminates(const std::vector<StmtP>& v) {
  for (auto& s : v) {
    if (s->kind == Stmt::Deliver) return true;
    if (s->kind == Stmt::If && s->hasElse && terminates(s->body) && terminates(s->elseBody)) return true;
    if (s->kind == Stmt::Loop && !s->e1 && !hasBreak(s->body)) return true;
    if (s->kind == Stmt::Cycle && !hasBreak(s->body)) return true;
    if ((s->kind == Stmt::Warehouse || s->kind == Stmt::Manifest || (s->kind == Stmt::Group && s->policy == 0)) && terminates(s->body)) return true;
    if (s->kind == Stmt::Check && s->hasPassed && s->hasElse &&
        terminates(s->body) && terminates(s->elseBody))
      return true;
  }
  return false;
}

class Sema {
 public:
  std::map<std::string, RecInfo> recs;
  std::map<std::string, FnInfo> fns;
  std::map<std::string, VarInfo> globals;
  std::vector<Diag> diags;

  void run(Program& P) {
    static const std::set<std::string> reserved = {"int", "int32", "byte", "float", "str",
                                                   "bool", "void", "nothing", "ptr", "slice",
                                                   "CheckResult", "CheckFailure"};
    // built-in checklist result records
    {
      Ty cf;
      cf.k = Ty::Rec;
      cf.rec = "CheckFailure";
      recs["CheckFailure"].pos = Pos{1, 1, 0};
      recs["CheckFailure"].fields = {{"name", Ty::of(Ty::Str)},
                                     {"requirement_index", Ty::of(Ty::Int)}};
      recs["CheckResult"].pos = Pos{1, 1, 0};
      recs["CheckResult"].fields = {{"total", Ty::of(Ty::Int)},
                                    {"passed", Ty::of(Ty::Int)},
                                    {"failed", Ty::of(Ty::Int)},
                                    {"failures", Ty::sliceOf(cf)}};
    }
    // 1. records
    std::set<const RecDecl*> skip;
    for (auto& r : P.recs) {
      if (reserved.count(r.name)) {
        diags.push_back({"E019", r.pos, "'" + r.name + "' is a built-in type name"});
        skip.insert(&r);
      } else if (recs.count(r.name)) {
        diags.push_back({"E019", r.pos, "record '" + r.name + "' is declared twice"});
        skip.insert(&r);
      } else {
        recs[r.name].pos = r.pos;
      }
    }
    for (auto& r : P.recs) {
      if (skip.count(&r)) continue;
      try {
        std::set<std::string> seen;
        for (auto& [fname, tr] : r.fields) {
          if (!seen.insert(fname).second)
            fail("E019", tr.pos, "duplicate field '" + fname + "' in record '" + r.name + "'");
          recs[r.name].fields.push_back({fname, resolve(tr, false)});
        }
      } catch (CompileError& e) {
        diags.push_back(e.d);
      }
    }
    detectRecordCycles();

    // 2. function signatures (user ships and externs)
    for (auto& f : P.fns) {
      try {
        f.retTy = resolve(f.ret, true);
        FnInfo fi;
        fi.decl = &f;
        fi.ret = f.retTy;
        for (auto& pr : f.params) {
          pr.ty = resolve(pr.tr, false);
          if (!pr.want) fi.nneed++;
        }
        if (f.isExtern) {
          auto okExt = [](const Ty& t) {
            return t.isNum() || t.k == Ty::Ptr || t.k == Ty::Void;
          };
          for (auto& pr : f.params) {
            if (pr.transit)
              fail("E025", pr.pos, "extern parameter '" + pr.name + "' cannot be 'transit'");
            if (pr.transitMut)
              fail("E025", pr.pos, "extern parameter '" + pr.name + "' cannot be 'transit_mut'");
            if (!okExt(pr.ty) || pr.ty.k == Ty::Void)
              fail("E025", pr.pos,
                   "extern parameter '" + pr.name + "' has type " + pr.ty.str() +
                       " (allowed: numeric types and ptr<T>)");
          }
          if (!okExt(f.retTy))
            fail("E025", f.ret.pos, "extern return type " + f.retTy.str() + " is not allowed");
        }
        auto ex = fns.find(f.name);
        if (ex != fns.end()) {
          if (f.isExtern && ex->second.decl->isExtern && sameSig(*ex->second.decl, f)) continue;
          fail("E019", f.pos, "function '" + f.name + "' is declared twice");
        }
        fns[f.name] = fi;
      } catch (CompileError& e) {
        diags.push_back(e.d);
      }
    }

    // 3. globals (names + types)
    int order = 0;
    for (auto& g : P.globals) {
      try {
        if (globals.count(g->name)) fail("E019", g->pos, "global '" + g->name + "' is declared twice");
        g->ty = resolve(g->tr, false);
        globals[g->name] = VarInfo{g->ty, g->isSeal, order++,
                                   (g->ty.k == Ty::Ptr || g->ty.k == Ty::Slice) ? 1 : 0,
                                   g->ty.k == Ty::Ptr || g->ty.k == Ty::Slice, false};
      } catch (CompileError& e) {
        diags.push_back(e.d);
      }
    }

    // 4. global initializers (evaluated in order at program start)
    for (auto& g : P.globals) {
      if (!globals.count(g->name)) continue;
      try {
        scopes.clear();
        initOrder = globals[g->name].order;
        Ty t = check(*g->e1, &g->ty);
        if (t != g->ty) fail("E004", g->e1->pos, "expected " + g->ty.str() + ", found " + t.str());
      } catch (CompileError& e) {
        diags.push_back(e.d);
      }
      initOrder = -1;
    }

    // 5. function bodies
    for (auto& f : P.fns) {
      if (f.isExtern) continue;
      if (!fns.count(f.name) || fns[f.name].decl != &f) continue;
      try {
        checkFn(f);
      } catch (CompileError& e) {
        diags.push_back(e.d);
      }
    }

    // 6. entry point
    auto it = fns.find("main");
    if (it == fns.end()) {
      diags.push_back({"E020", Pos{1, 1, 0}, "program has no entry point 'ship main()'"});
    } else {
      FnDecl& m = *it->second.decl;
      if (m.isExport)
        diags.push_back({"E050", m.pos,
                         "'main' is the entry point and cannot be exported (remove 'export')"});
      bool ok = false;
      if (!m.isExtern) {
        if (m.params.empty()) ok = m.retTy.k == Ty::Void || m.retTy.k == Ty::Int;
        else if (m.params.size() == 2 && !m.params[0].want && !m.params[1].want)
          ok = m.params[0].ty == Ty::of(Ty::Int32) &&
               m.params[1].ty == Ty::ptrTo(Ty::ptrTo(Ty::of(Ty::Byte))) && m.retTy.k == Ty::Int;
      }
      if (!ok)
        diags.push_back({"E020", m.pos,
                         "'main' must be 'main() -> void|int' or "
                         "'main(need argc: int32, need argv: ptr<ptr<byte>>) -> int'"});
    }
  }

 private:
  struct LV {
    Ty ty;
    bool seal;
    std::string root;
  };
  std::vector<std::map<std::string, VarInfo>> scopes;
  Ty curRet;
  int loopDepth = 0;
  int initOrder = -1;
  int declOrder = 0;   // per-function declaration counter (cleanup is reverse order)
  int region = 0;      // current warehouse nesting level
  bool inAllGroup = false;             // checking a 'dispatch ALL' member
  // Variables whose (make-born) pointer value escapes by being passed as a
  // ptr<T> argument anywhere in the function: the callee may store it (the
  // container-push idiom) or consume it, so their disposal stays manual.
  std::map<std::string, std::set<std::string>> ptrEscape;
  std::string curFn;                   // function currently being checked
  // Functions that deliver an expression containing a call: the callee may
  // return a view of one of this function's own seal buffers (the
  // str_from_cstr/realpath idiom), so their disposal stays manual (v1.4
  // behavior) instead of automatic.
  std::map<std::string, bool> looseSeal;

  // One use of an owned resource as an argument inside a dispatch ALL group
  // (threads run concurrently, so incompatible uses are rejected).
  struct RootUse {
    std::string root;
    bool mut;        // passed to a transit_mut parameter
    bool borrow;     // passed to a transit/transit_mut parameter
    bool heap;       // plain by-value argument of str/slice/record type
    Pos pos;
  };
  std::vector<RootUse> groupUses;      // uses seen across the group's members

  static bool sameSig(const FnDecl& a, const FnDecl& b) {
    if (a.retTy != b.retTy || a.params.size() != b.params.size()) return false;
    for (size_t i = 0; i < a.params.size(); ++i)
      if (a.params[i].ty != b.params[i].ty) return false;
    return true;
  }

  Ty resolve(const TypeRef& tr, bool allowVoid) {
    const std::string& n = tr.name;
    Ty t;
    if (n == "ptr" || n == "slice") {
      if (tr.args.size() != 1) fail("E001", tr.pos, "'" + n + "' needs one type argument, e.g. " + n + "<int>");
      Ty e = resolve(tr.args[0], false);
      t = n == "ptr" ? Ty::ptrTo(e) : Ty::sliceOf(e);
    } else if (n == "int") t = Ty::of(Ty::Int);
    else if (n == "int32") t = Ty::of(Ty::Int32);
    else if (n == "byte") t = Ty::of(Ty::Byte);
    else if (n == "float") t = Ty::of(Ty::Float);
    else if (n == "str") t = Ty::of(Ty::Str);
    else if (n == "bool") t = Ty::of(Ty::Bool);
    else if (n == "void") t = Ty::of(Ty::Void);
    else if (n == "nothing") t = Ty::of(Ty::Nothing);
    // v1.7 numeric foundation: explicit widths; documented aliases
    else if (n == "int8") t = Ty::of(Ty::Int8);
    else if (n == "int16") t = Ty::of(Ty::Int16);
    else if (n == "uint8") t = Ty::of(Ty::Byte);
    else if (n == "uint16") t = Ty::of(Ty::Uint16);
    else if (n == "uint32") t = Ty::of(Ty::Uint32);
    else if (n == "int64") t = Ty::of(Ty::Int);
    else if (n == "uint64") t = Ty::of(Ty::Uint64);
    else if (n == "float32") t = Ty::of(Ty::Float32);
    else if (n == "float64") t = Ty::of(Ty::Float);
    else if (n == "array") {
      if (tr.args.size() != 1)
        fail("E001", tr.pos, "'array' needs an element type and a count, e.g. array<int32, 4>");
      Ty e = resolve(tr.args[0], false);
      if (tr.n < 0 || tr.n > 2147483647LL)
        fail("E001", tr.pos, "array element count must be between 0 and 2147483647");
      t = Ty::arrayOf(e, tr.n);
    }
    else if (recs.count(n)) {
      t.k = Ty::Rec;
      t.rec = n;
    } else {
      fail("E001", tr.pos, "unknown type '" + n + "'");
    }
    if (t.k == Ty::Void && !allowVoid) fail("E004", tr.pos, "'void' is only valid as a function return type");
    return t;
  }

  void detectRecordCycles() {
    std::map<std::string, int> state;
    std::function<void(const std::string&)> dfs = [&](const std::string& n) {
      state[n] = 1;
      for (auto& [fname, ft] : recs[n].fields) {
        if (ft.k != Ty::Rec) continue;  // ptr/slice/str fields are indirection
        if (state[ft.rec] == 1) {
          diags.push_back({"E004", recs[n].pos, "record '" + n + "' contains itself by value (via '" + ft.rec + "')"});
        } else if (state[ft.rec] == 0) {
          dfs(ft.rec);
        }
      }
      state[n] = 2;
    };
    for (auto& [n, info] : recs)
      if (state[n] == 0) dfs(n);
  }

  // ---- scopes ----
  const VarInfo* lookup(const std::string& n, Pos p) {
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
      auto f = it->find(n);
      if (f != it->end()) return &f->second;
    }
    auto g = globals.find(n);
    if (g != globals.end()) {
      if (initOrder >= 0 && g->second.order >= initOrder)
        fail("E017", p, "global '" + n + "' is used before its initialization");
      return &g->second;
    }
    fail("E017", p, "unknown name '" + n + "'");
  }
  void declare(const std::string& n, Ty t, bool seal, Pos p, int custody = 0, bool transit = false,
               bool transitMut = false) {
    bool exists = globals.count(n) > 0;
    for (auto& s : scopes) exists = exists || s.count(n) > 0;
    if (exists) fail("E015", p, "name '" + n + "' is already declared in an enclosing scope (no shadowing)");
    VarInfo v;
    v.ty = t;
    v.seal = seal;
    v.custody = custody;
    v.heap = t.k == Ty::Ptr || t.k == Ty::Slice;
    v.transit = transit || transitMut;  // a mutable borrow is still a borrow
    v.transitMut = transitMut;
    v.depth = (int)scopes.size();
    v.region = region;
    v.order = ++declOrder;
    v.declPos = p;
    scopes.back()[n] = std::move(v);
  }

  // Read a variable, rejecting moved/released resources.
  const VarInfo* useVar(const std::string& n, Pos p) {
    const VarInfo* v = lookup(n, p);
    if (v->custody == 2)
      failNote("E028", p, "use of moved resource '" + n + "' (ownership was transferred)",
               "'" + n + "' was moved here", v->movePos);
    if (v->custody == 3)
      failNote("E029", p, "use of released resource '" + n + "'",
               "'" + n + "' was released here", v->releasePos);
    return v;
  }

  // Mutable access for custody state transitions.
  VarInfo* findVar(const std::string& n) {
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
      auto f = it->find(n);
      if (f != it->end()) return &f->second;
    }
    auto g = globals.find(n);
    if (g != globals.end()) return &g->second;
    return nullptr;
  }
  bool isLocalVar(const std::string& n) {
    for (auto& sc : scopes)
      if (sc.count(n)) return true;
    return false;
  }

  // A plain copy (`cargo ys = xs`) of an owned heap value is an alias: the
  // source keeps the cleanup duty. Returns the owning name the copy points at
  // (following alias chains), or "" when the source owns nothing.
  std::string aliasRoot(const std::string& srcName) {
    VarInfo* v = findVar(srcName);
    if (!v) return "";
    if (!v->aliasOf.empty()) return v->aliasOf;
    if (v->custody == 1) return srcName;
    return "";
  }

  // First live variable (in the current scopes) that is a plain-copy alias of
  // `root` — used to reject disposing a resource that is still borrowed.
  std::string liveAliasOf(const std::string& root) {
    for (auto& sc : scopes)
      for (auto& [n, v] : sc)
        if (v.aliasOf == root) return n;
    return "";
  }

  // Reading or writing 'm.f' when that field was already moved out by
  // 'transfer m.f' (unit-owned records: manifests and transfer-received records).
  void checkFieldMoved(const Expr& e) {
    if (e.kind != Expr::Field || e.args.empty() || e.args[0]->kind != Expr::Ident) return;
    VarInfo* v = findVar(e.args[0]->sval);
    if (v && v->custody == 1 && v->ty.k == Ty::Rec && v->movedFields.count(e.sval)) {
      auto fp = v->movedFieldPos.find(e.sval);
      Pos where = fp != v->movedFieldPos.end() ? fp->second : v->declPos;
      failNote("E028", e.pos, "use of moved resource '" + e.args[0]->sval + "." + e.sval +
                 "' (ownership was transferred)",
                 "'" + e.args[0]->sval + "." + e.sval + "' was moved out here", where);
    }
  }

  // The owner variable whose memory this heap-ish value aliases, when that
  // owner is a local resource the compiler disposes of automatically
  // ("" = no tracked borrow: globals, parameters, temporaries, plain values).
  std::string borrowRootOf(const Expr& base, const Ty& result) {
    bool heapish = result.k == Ty::Ptr || result.k == Ty::Str || result.k == Ty::Slice || result.k == Ty::Rec;
    if (!heapish) return "";
    if (base.kind == Expr::Ident) {
      std::string r = aliasRoot(base.sval);
      if (!r.empty() && isLocalVar(r)) return r;
      return "";
    }
    if (base.kind == Expr::Field || base.kind == Expr::Index || base.kind == Expr::Deref)
      return base.borrow;  // a view of a view
    return "";
  }

  // A view of the owned local `R` must not outlive `R`'s automatic disposal.
  // `dv` is the destination variable (nullptr for the function result).
  void checkEscape(const std::string& R, const VarInfo* dv, Pos p, const char* what) {
    VarInfo* rv = findVar(R);
    if (!rv || !isLocalVar(R)) return;  // globals/params: nothing to escape
    if (rv->custody != 1 || !(rv->heap || rv->ty.k == Ty::Rec)) return;
    bool escapes;
    if (dv)
      escapes = dv->depth == 0 ||                                        // global destination
                rv->depth > dv->depth ||                                 // owner in an inner scope (dies first)
                (rv->depth == dv->depth && rv->order > dv->order);       // owner disposed before dest
    else
      escapes = true;                                                    // function result
    if (!escapes) return;
    if (rv->region > 0)
      fail("E034", p, std::string(what) + " of '" + R + "' outlives the warehouse region that owns its storage");
    fail("E031", p, std::string(what) + " of '" + R + "' outlives its owner ('" + R +
                       "' is disposed of when its scope ends; 'transfer " + R + "' moves it out)");
  }

  // v1.7: a slice view of a local array must not outlive the array's scope
  // (arrays are inline values; custody does not track them).
  void checkArrayViewEscape(const std::string& R, const VarInfo* dv, Pos p) {
    VarInfo* rv = findVar(R);
    if (!rv || !isLocalVar(R)) return;
    if (rv->ty.k != Ty::Arr) return;
    bool escapes = dv->depth == 0 || rv->depth > dv->depth ||
                   (rv->depth == dv->depth && rv->order > dv->order);
    if (escapes)
      fail("E031", p, "view of '" + R + "' outlives the array ('" + R +
                          "' is an array value; copy the elements instead)");
  }

  // `m.field` where m is a manifest (or a record received by transfer): its
  // heap fields are disposed as a unit, so they cannot be dropped or
  // reassigned one by one (the initial manifest restriction).
  bool manifestField(const Expr& e) {
    if (e.kind != Expr::Field || e.args.empty() || e.args[0]->kind != Expr::Ident) return false;
    VarInfo* v = findVar(e.args[0]->sval);
    return v && v->ty.k == Ty::Rec && v->custody == 1;
  }

  // ---- functions & statements ----
  void checkFn(FnDecl& f) {
    scopes.clear();
    initOrder = -1;
    declOrder = 0;
    region = 0;
    curFn = f.name;
    for (auto& pr : f.params) {
      if (!pr.want) continue;
      Ty t = check(*pr.def, &pr.ty);
      if (t != pr.ty)
        fail("E004", pr.def->pos, "default for '" + pr.name + "': expected " + pr.ty.str() + ", found " + t.str());
    }
    scopes.emplace_back();
    curRet = f.retTy;
    loopDepth = 0;
    for (auto& pr : f.params) {
      declare(pr.name, pr.ty, /*seal=*/true, pr.pos, /*custody=*/4, pr.transit, pr.transitMut);
      findVar(pr.name)->depth = 0;  // parameters live for the whole function
    }
    checkStmts(f.body);
    scopes.clear();
    if (curRet.k != Ty::Void && !terminates(f.body))
      fail("E010", f.pos, "function '" + f.name + "' does not deliver a " + curRet.str() + " on every path");
    looseSeal[f.name] = false;
    if (hasCallDeliver(f.body)) looseSeal[f.name] = true;
  }

  static bool hasCall(const Expr& e) {
    if (e.kind == Expr::Call) return true;
    for (auto& a : e.args)
      if (hasCall(*a)) return true;
    return false;
  }
  static bool hasCallDeliver(const std::vector<StmtP>& v) {
    for (auto& s : v) {
      if (s->kind == Stmt::Deliver && s->e1 && hasCall(*s->e1)) return true;
      if (hasCallDeliver(s->body) || hasCallDeliver(s->elseBody)) return true;
    }
    return false;
  }

 public:
  // disposal of seal buffers stays manual in functions that deliver calls
  bool sealLoose(const std::string& fn) const {
    auto it = looseSeal.find(fn);
    return it != looseSeal.end() && it->second;
  }
  // this binding's pointer escapes through ptr arguments: manual disposal
  bool ptrEscapes(const std::string& fn, const std::string& var) const {
    auto it = ptrEscape.find(fn);
    return it != ptrEscape.end() && it->second.count(var) > 0;
  }

  void checkBlock(std::vector<StmtP>& v) {
    scopes.emplace_back();
    checkStmts(v);
    scopes.pop_back();
  }
  void checkStmts(std::vector<StmtP>& v) {
    for (auto& s : v) {
      try {
        checkStmt(*s);
      } catch (CompileError& e) {
        diags.push_back(e.d);
        if (s->kind == Stmt::Bind && !s->name.empty() && !scopes.back().count(s->name) && !globals.count(s->name)) {
          try {
            scopes.back()[s->name] = VarInfo{resolve(s->tr, false), s->isSeal, 0};
          } catch (CompileError&) {
          }
        }
      }
    }
  }

  void need(const Ty& want, const Ty& got, Pos p, const char* code = "E004") {
    if (want != got) fail(code, p, "expected " + want.str() + ", found " + got.str());
  }

  Ty checkResultTy() {
    Ty t;
    t.k = Ty::Rec;
    t.rec = "CheckResult";
    return t;
  }

  // Cross-member borrow conflicts in a 'dispatch ALL' group: the calls run on
  // threads, so a transit_mut borrow may not overlap any other use of the
  // same owned resource in another member.
  void checkGroupUses() {
    std::map<std::string, size_t> first;
    for (size_t k = 0; k < groupUses.size(); ++k) {
      auto it = first.find(groupUses[k].root);
      if (it == first.end()) {
        first[groupUses[k].root] = k;
        continue;
      }
      const RootUse& f = groupUses[it->second];
      const RootUse& u = groupUses[k];
      if (f.mut || u.mut)
        fail("E032", u.pos, "conflicting mutable borrow of '" + u.root +
               "' in a 'dispatch ALL' group (another member uses '" + u.root + "' concurrently)");
    }
    groupUses.clear();
  }

  void checkReqGroup(const CheckReq& g) {
    if (g.group.empty())
      fail("E040", g.pos, "group '" + g.name + "' must contain at least one requirement");
    std::set<std::string> groups;
    for (auto& r : g.group) {
      try {
        if (r.isGroup) {
          if (!groups.insert(r.name).second)
            fail("E041", r.pos, "duplicate group '" + r.name + "' in group '" + g.name + "'");
          checkReqGroup(r);
        } else {
          Ty t = check(*r.expr);
          if (t.k != Ty::Bool)
            fail("E042", r.expr->pos,
                 "requirement '" + r.name + "' must be bool, found " + t.str());
        }
      } catch (CompileError& e) {
        diags.push_back(e.d);
      }
    }
  }

  void checkChecklist(Stmt& s) {
    if (s.reqs.empty())
      fail("E040", s.pos, "checklist must contain at least one requirement");
    std::set<std::string> groups;
    for (auto& r : s.reqs) {
      try {
        if (r.isGroup) {
          if (!groups.insert(r.name).second)
            fail("E041", r.pos, "duplicate group '" + r.name + "' in checklist");
          checkReqGroup(r);
        } else {
          Ty t = check(*r.expr);
          if (t.k != Ty::Bool)
            fail("E042", r.expr->pos,
                 "requirement '" + r.name + "' must be bool, found " + t.str());
        }
      } catch (CompileError& e) {
        diags.push_back(e.d);
      }
    }
    if (s.hasPassed) {
      scopes.emplace_back();
      scopes.back()["result"] = VarInfo{checkResultTy(), true, 0};
      checkStmts(s.body);
      scopes.pop_back();
    }
    if (s.hasElse) {
      scopes.emplace_back();
      scopes.back()["result"] = VarInfo{checkResultTy(), true, 0};
      checkStmts(s.elseBody);
      scopes.pop_back();
    }
  }

  void checkManifest(Stmt& s) {
    if (recs.count(s.name)) fail("E019", s.pos, "manifest '" + s.name + "' is already declared");
    RecInfo info;
    info.pos = s.pos;
    scopes.emplace_back();
    for (auto& m : s.body) {
      if (m->kind != Stmt::Bind) {
        diags.push_back({"E036", m->pos, "manifest '" + s.name + "' may only contain cargo/seal declarations"});
        continue;
      }
      try {
        m->ty = resolve(m->tr, false);
        Ty it = check(*m->e1, &m->ty);
        need(m->ty, it, m->e1->pos);
        if (m->ty.k == Ty::Rec && m->ty.rec == s.name)
          fail("E004", m->pos, "manifest '" + s.name + "' cannot contain itself by value");
        info.fields.push_back({m->name, m->ty});
      } catch (CompileError& e) {
        diags.push_back(e.d);
      }
    }
    scopes.pop_back();
    recs[s.name] = info;
    Ty mt;
    mt.k = Ty::Rec;
    mt.rec = s.name;
    declare(s.name, mt, false, s.pos, 1, false);  // the manifest owns its fields as a unit
  }

  void checkStmt(Stmt& s) {
    switch (s.kind) {
      case Stmt::Bind: {
        s.ty = resolve(s.tr, false);
        Ty it = check(*s.e1, &s.ty);
        need(s.ty, it, s.e1->pos);
        int custody = 0;
        bool heap = s.ty.k == Ty::Ptr || s.ty.k == Ty::Slice;
        if (heap && (s.e1->kind == Expr::Make || s.e1->kind == Expr::Transfer)) custody = 1;
        // a manifest/record received by transfer owns its heap fields as a unit
        if (s.ty.k == Ty::Rec && s.e1->kind == Expr::Transfer) custody = 1;
        declare(s.name, s.ty, s.isSeal, s.pos, custody, false);
        // A plain copy of an owned heap value is an alias (not a move).
        if ((heap || s.ty.k == Ty::Rec) && s.e1->kind == Expr::Ident)
          scopes.back()[s.name].aliasOf = aliasRoot(s.e1->sval);
        break;
      }
      case Stmt::Deliver:
        if (s.e1) {
          Ty t = check(*s.e1, &curRet);
          if (curRet.k == Ty::Void) fail("E010", s.pos, "void function cannot deliver a value");
          need(curRet, t, s.e1->pos, "E010");
          // Delivering an owned local transfers ownership out of the function;
          // delivering a plain copy hands out the owner's resource instead.
          if (s.e1->kind == Expr::Ident) {
            VarInfo* v = findVar(s.e1->sval);
            if (v && v->custody == 1 && isLocalVar(s.e1->sval)) {
              v->custody = 2;
              v->movePos = s.pos;
              s.e1->moveRoot = s.e1->sval;
            }
            if (v && !v->aliasOf.empty()) {
              VarInfo* r = findVar(v->aliasOf);
              if (r && r->custody == 1) {
                r->custody = 2;
                r->movePos = s.pos;
              }
              s.e1->moveRoot = v->aliasOf;
            }
            if (v && !isLocalVar(s.e1->sval)) s.e1->moveRoot = "";  // globals keep ownership
          } else if (!s.e1->borrow.empty()) {
            // A view of an owned local: a seal buffer hands its storage to the
            // caller (the str_to_cstr idiom); a cargo owner would free it on
            // exit, so the view would dangle.
            std::string R = s.e1->borrow;
            VarInfo* rv = findVar(R);
            // a slice view of a local array must not leave the function:
            // the array's storage is inline and dies with the frame
            if (rv && isLocalVar(R) && rv->ty.k == Ty::Arr && rv->depth > 0)
              fail("E031", s.e1->pos, "view of '" + R + "' escapes the function ('" + R +
                     "' is an array value; return the array itself or copy the elements)");
            if (rv && isLocalVar(R) && rv->custody == 1 && (rv->heap || rv->ty.k == Ty::Rec)) {
              if (rv->seal) {
                rv->custody = 2;
                rv->movePos = s.pos;
                s.e1->moveRoot = R;
              } else if (rv->region > 0) {
                fail("E034", s.e1->pos, "view of '" + R + "' outlives the warehouse region that owns its storage");
              } else if (rv->ty.k == Ty::Rec) {
                fail("E031", s.e1->pos, "view of '" + R + "' escapes the function ('" + R +
                       "' owns its storage as a unit; 'transfer " + R + ".<field>' moves a resource out)");
              } else {
                fail("E031", s.e1->pos, "view of '" + R + "' escapes the function ('" + R +
                       "' is disposed of when it exits; deliver '" + R + "' itself, or use a 'seal' buffer)");
              }
            }
          }
        } else if (curRet.k != Ty::Void) {
          fail("E010", s.pos, "bare 'deliver' in a function returning " + curRet.str());
        }
        break;
      case Stmt::Drop: {
        Ty t = check(*s.e1);
        if (t.k != Ty::Ptr && t.k != Ty::Slice)
          fail("E024", s.pos, "'drop' needs a ptr or slice, found " + t.str());
        // E037: the cleanup the compiler generates also owns this storage.
        if (s.e1->kind == Expr::Field && s.e1->sval == "ptr" && !s.e1->args.empty()) {
          const Expr& b = *s.e1->args[0];
          if (b.kind == Expr::Ident) {
            VarInfo* v = findVar(b.sval);
            if (v && v->custody == 1 && v->heap)
              fail("E037", s.pos, "cannot drop '" + b.sval + ".ptr': the buffer is owned by '" + b.sval +
                     "' (drop '" + b.sval + "' instead)");
          } else if (b.kind == Expr::Field && !b.args.empty() && b.args[0]->kind == Expr::Ident) {
            VarInfo* mv = findVar(b.args[0]->sval);
            if (mv && mv->custody == 1 && mv->ty.k == Ty::Rec)
              fail("E037", s.pos,
                     "cannot drop '" + b.args[0]->sval + "." + b.sval + ".ptr': the buffer belongs to '" +
                     b.args[0]->sval + "' as a unit (release '" + b.args[0]->sval + "' instead)");
          }
        }
        if (s.e1->kind == Expr::Unary && s.e1->op == "addr")
          fail("E037", s.pos, "cannot drop the address of a local (nothing was heap-allocated here)");
        if (manifestField(*s.e1))
          fail("E033", s.pos, "cannot drop '" + s.e1->args[0]->sval + "." + s.e1->sval +
                             "': its resources belong to the manifest '" + s.e1->args[0]->sval +
                             "' as a unit (release '" + s.e1->args[0]->sval + "' instead)");
        if (s.e1->kind == Expr::Ident) {
          VarInfo* v = findVar(s.e1->sval);
          if (v && v->transit)
            fail("E033", s.pos, "cannot drop borrowed resource '" + s.e1->sval + "'");
          if (v && !v->aliasOf.empty())
            fail("E033", s.pos, "cannot drop '" + s.e1->sval + "': it is a plain copy of the owned resource '" +
                             v->aliasOf + "' (drop '" + v->aliasOf + "' or use 'transfer')");
          if (v && v->custody == 1) {
            std::string a = liveAliasOf(s.e1->sval);
            if (!a.empty())
              fail("E033", s.pos, "cannot drop '" + s.e1->sval + "': '" + a + "' still borrows it");
            v->custody = 3;
          }
        }
        break;
      }
      case Stmt::Release: {
        Ty t = check(*s.e1);
        if (s.e1->kind != Expr::Ident)
          fail("E030", s.pos, "'release' needs a variable, found " + t.str());
        VarInfo* v = findVar(s.e1->sval);
        if (v && !isLocalVar(s.e1->sval))
          fail("E030", s.pos, "cannot release global resource '" + s.e1->sval + "'");
        if (v && v->transit)
          fail("E033", s.pos, "cannot release borrowed resource '" + s.e1->sval + "'");
        if (v && !v->aliasOf.empty())
          fail("E033", s.pos, "cannot release '" + s.e1->sval + "': it is a plain copy of the owned resource '" +
                             v->aliasOf + "' (release '" + v->aliasOf + "' or use 'transfer')");
        if (v && v->custody == 2)
          failNote("E028", s.pos, "use of moved resource '" + s.e1->sval + "'",
                   "'" + s.e1->sval + "' was moved here", v->movePos);
        if (v && v->custody == 3)
          failNote("E029", s.pos, "resource '" + s.e1->sval + "' is already released",
                   "'" + s.e1->sval + "' was released here", v->releasePos);
        if (v && v->custody != 4) {
          std::string a = liveAliasOf(s.e1->sval);
          if (!a.empty())
            fail("E033", s.pos, "cannot release '" + s.e1->sval + "': '" + a + "' still borrows it");
          v->custody = 3;
          v->releasePos = s.pos;
        }
        break;
      }
      case Stmt::Warehouse:
        region++;
        checkBlock(s.body);
        region--;
        break;
      case Stmt::Group: {
        if (s.policy > 1)
          fail("E049", s.pos, "a dispatch group is 'dispatch { }' (one at a time) or 'dispatch ALL { }' (simultaneous); ANY and NONE are not dispatch policies");
        if (s.body.empty())
          fail("E048", s.pos, "a dispatch group must contain at least one statement");
        if (s.policy == 0) {  // one at a time: an ordinary scoped block
          checkBlock(s.body);
          break;
        }
        // 'dispatch ALL': every member is a dispatch call started together
        scopes.emplace_back();
        groupUses.clear();
        inAllGroup = true;
        for (auto& m : s.body) {
          try {
            if (m->kind != Stmt::ExprS || !m->e1 || m->e1->kind != Expr::Call)
              fail("E047", m->pos, "'dispatch ALL' may only contain dispatch calls");
            checkStmt(*m);
          } catch (CompileError& e) {
            diags.push_back(e.d);
          }
        }
        inAllGroup = false;
        try {
          checkGroupUses();
        } catch (CompileError& e) {
          diags.push_back(e.d);
        }
        scopes.pop_back();
        break;
      }
      case Stmt::Manifest:
        checkManifest(s);
        break;
      case Stmt::If: {
        Ty c = check(*s.e1);
        if (c.k != Ty::Bool) fail("E012", s.e1->pos, "if condition must be bool, found " + c.str());
        checkBlock(s.body);
        if (s.hasElse) checkBlock(s.elseBody);
        break;
      }
      case Stmt::Loop:
        if (s.e1) {
          Ty c = check(*s.e1);
          if (c.k != Ty::Bool) fail("E012", s.e1->pos, "loop condition must be bool, found " + c.str());
        }
        loopDepth++;
        checkBlock(s.body);
        loopDepth--;
        break;
      case Stmt::Break:
      case Stmt::Continue:
      case Stmt::Skip:
      case Stmt::Abort:
      case Stmt::Handoff:
        if (loopDepth == 0) fail("E011", s.pos, "'break'/'continue' outside of a loop");
        break;
      case Stmt::Check:
        checkChecklist(s);
        break;
      case Stmt::Route: {
        Ty ct = check(*s.e1);
        if (ct.k == Ty::Arr && !isPlace(*s.e1))
          fail("E023", s.e1->pos, "cannot iterate a temporary array (store it in a variable first)");
        if (ct.k != Ty::Slice && ct.k != Ty::Str && ct.k != Ty::Arr)
          fail("E044", s.e1->pos,
               "route needs a slice, str or array, found " + ct.str());
        Ty item = ct.k == Ty::Str ? Ty::of(Ty::Byte) : ct.elem();
        scopes.emplace_back();
        loopDepth++;
        try {
          if (!s.name2.empty()) declare(s.name2, Ty::of(Ty::Int), true, s.pos);
          declare(s.name, item, true, s.pos);
          checkStmts(s.body);
        } catch (CompileError& e) {
          diags.push_back(e.d);
        }
        loopDepth--;
        scopes.pop_back();
        break;
      }
      case Stmt::Repeat: {
        Ty ct = check(*s.e1);
        if (ct.k != Ty::Int)
          fail("E045", s.e1->pos, "repeat count must be int, found " + ct.str());
        scopes.emplace_back();
        loopDepth++;
        try {
          if (!s.name2.empty()) declare(s.name2, Ty::of(Ty::Int), true, s.pos);
          checkStmts(s.body);
        } catch (CompileError& e) {
          diags.push_back(e.d);
        }
        loopDepth--;
        scopes.pop_back();
        break;
      }
      case Stmt::Until: {
        Ty c = check(*s.e1);
        if (c.k != Ty::Bool)
          fail("E046", s.e1->pos, "until condition must be bool, found " + c.str());
        loopDepth++;
        checkBlock(s.body);
        loopDepth--;
        break;
      }
      case Stmt::Cycle:
        loopDepth++;
        checkBlock(s.body);
        loopDepth--;
        break;
      case Stmt::Assign: {
        LV lv = lvalue(*s.lhs);
        checkFieldMoved(*s.lhs);
        if (manifestField(*s.lhs))
          fail("E036", s.pos, "cannot reassign '" + s.lhs->args[0]->sval + "." + s.lhs->sval +
                                "': a manifest's resources move as a unit (release '" +
                                s.lhs->args[0]->sval + "' or assign a whole manifest)");
        Ty rt = check(*s.e1, &lv.ty);
        VarInfo* rootVar = lv.root.empty() ? nullptr : findVar(lv.root);
        if (lv.seal && !(rootVar && rootVar->transitMut)) {
          std::string msg = "cannot reassign '" + lv.root + "': it is immutable (seal or parameter)";
          std::string help;
          if (rootVar && rootVar->custody == 4)
            help = "parameters are immutable; copy it into a 'cargo' local to mutate the copy";
          else
            help = "declare it with 'cargo' instead of 'seal' to make it mutable";
          if (rootVar && isLocalVar(lv.root))
            failFull("E005", s.pos, msg, help, "'" + lv.root + "' was declared here", rootVar->declPos);
          else
            failHelp("E005", s.pos, msg, help);
        }
        need(lv.ty, rt, s.e1->pos);
        VarInfo* lhs = s.lhs->kind == Expr::Ident ? findVar(s.lhs->sval) : nullptr;
        VarInfo* rhs = s.e1->kind == Expr::Ident ? findVar(s.e1->sval) : nullptr;
        // Assignment moves an owned cargo local out of the source (the
        // destination, or the field, takes the resource); a seal owner or a
        // global keeps its resource and the destination becomes an alias.
        bool rhsWasOwner = rhs && rhs->custody == 1 && !rhs->seal && isLocalVar(s.e1->sval);
        // An unrooted destination (slice/ptr element, deref field) is managed
        // manually: an owned source — or a view of one — hands its resource
        // over and leaves the tracked world (buf_reserve's `b^.data = nb.ptr`,
        // liststr_push's `l^.data = nd`).
        if (lv.root.empty() && rhs && rhs->custody == 1 && isLocalVar(s.e1->sval)) {
          rhs->custody = 2;
          rhs->movePos = s.pos;
          s.e1->moveRoot = s.e1->sval;
        } else if (lv.root.empty() && !s.e1->borrow.empty()) {
          VarInfo* rv = findVar(s.e1->borrow);
          if (rv && isLocalVar(s.e1->borrow) && rv->custody == 1 && (rv->heap || rv->ty.k == Ty::Rec)) {
            rv->custody = 2;
            rv->movePos = s.pos;
            if (rv->ty.k == Ty::Rec && s.e1->kind == Expr::Field) {
              rv->movedFields.insert(s.e1->sval);
              rv->movedFieldPos[s.e1->sval] = s.pos;
              s.e1->moveRoot = s.e1->borrow + "." + s.e1->sval;
            } else {
              s.e1->moveRoot = s.e1->borrow;
            }
          }
        }
        // E035: ownership must not silently escape its warehouse region.
        if (rhsWasOwner && rhs->region > 0 && lhs && lhs->region < rhs->region)
          fail("E035", s.pos, "ownership of '" + s.e1->sval + "' escapes its warehouse region (write 'transfer " +
                 s.e1->sval + "' to move it out explicitly)");
        // E031/E034: a view must not outlive its owner. Destinations the
        // compiler cannot root (index/deref lvalues) are managed manually.
        if (!s.e1->borrow.empty() && !lv.root.empty())
          checkEscape(s.e1->borrow, lhs, s.pos, "view");
        if (!s.e1->borrow.empty() && lhs) checkArrayViewEscape(s.e1->borrow, lhs, s.pos);
        if (rhsWasOwner) {
          rhs->custody = 2;
          rhs->movePos = s.pos;
        }
        if (lhs && lhs != rhs) {
          if (lhs->custody == 1 && lhs->heap) {
            lhs->custody = 3;  // old resource disposed
            lhs->releasePos = s.pos;
          }
          bool rhsOwned = s.e1->kind == Expr::Make || s.e1->kind == Expr::Transfer || rhsWasOwner ||
                          !s.e1->moveRoot.empty();
          lhs->custody = rhsOwned ? 1 : 0;
          lhs->aliasOf = (rhs && !rhsOwned) ? aliasRoot(s.e1->sval) : "";
        }
        if (s.e1->moveRoot.empty()) s.e1->moveRoot = rhsWasOwner ? s.e1->sval : "";
        break;
      }
      case Stmt::ExprS: check(*s.e1); break;
    }
  }

  Ty fieldOf(const Ty& b, const std::string& f, Pos p) {
    if (b.k == Ty::Rec) {
      for (auto& [n, t] : recs[b.rec].fields)
        if (n == f) return t;
      fail("E008", p, "record '" + b.rec + "' has no field '" + f + "'");
    }
    if (b.k == Ty::Str || b.k == Ty::Slice) {
      if (f == "ptr") return Ty::ptrTo(b.k == Ty::Str ? Ty::of(Ty::Byte) : b.elem());
      if (f == "len") return Ty::of(Ty::Int);
      fail("E008", p, b.str() + " has no field '" + f + "' (fields: ptr, len)");
    }
    fail("E007", p, "field access on non-record type " + b.str());
  }

  // A place: something that can be assigned to or have its address taken.
  LV lvalue(Expr& e) {
    switch (e.kind) {
      case Expr::Ident: {
        const VarInfo* v = useVar(e.sval, e.pos);
        e.ty = v->ty;
        return LV{v->ty, v->seal, e.sval};
      }
      case Expr::Field: {
        checkFieldMoved(e);
        LV b = lvalue(*e.args[0]);
        e.ty = fieldOf(b.ty, e.sval, e.pos);
        return LV{e.ty, b.seal, b.root};
      }
      case Expr::Index:
      case Expr::Deref: {
        if (e.kind == Expr::Index) {
          // establish the base's type first (fresh Ident nodes have no ty yet)
          Ty bt0 = check(*e.args[0]);
          if (bt0.k == Ty::Arr) {
            // indexing an array writes the array's own storage: the base's
            // immutability (E005) and root apply
            if (!isPlace(*e.args[0]))
              fail("E023", e.pos, "cannot index a temporary array (store it in a variable first)");
            LV b = lvalue(*e.args[0]);
            e.ty = checkInner(e, nullptr);
            return LV{e.ty, b.seal, b.root};
          }
        }
        e.ty = checkInner(e, nullptr);
        return LV{e.ty, false, ""};
      }
      default: fail("E022", e.pos, "this expression is not a place (variable, field, index or deref)");
    }
  }

  // ---- expressions ----
  Ty check(Expr& e, const Ty* expect = nullptr) {
    e.ty = checkInner(e, expect);
    return e.ty;
  }

  static bool convertible(const Ty& a, const Ty& b) {
    if (a.isNum() && b.isNum()) return true;
    if (a.k == Ty::Ptr && b.k == Ty::Ptr) return true;
    if (a.k == Ty::Ptr && (b.k == Ty::Int || b.k == Ty::Uint64)) return true;
    if ((a.k == Ty::Int || a.k == Ty::Uint64) && b.k == Ty::Ptr) return true;
    // ptr<array<T, N>> -> slice<T>: a borrowing view of the array's storage
    if (a.k == Ty::Ptr && a.el && a.el->k == Ty::Arr && b.k == Ty::Slice && a.el->el &&
        *a.el->el == b.elem())
      return true;
    return false;
  }

  // v1.7 literal adaptation: a compile-time constant adopts the context's
  // numeric type when its value provably fits (nothing is lost silently).
  static bool fitsLit(int64_t v, const Ty& t) {
    if (t.isInteger()) {
      unsigned w = t.width();
      if (t.isUnsigned()) {
        if (w >= 64) return true;
        return v >= 0 && v < (int64_t(1) << w);
      }
      if (w >= 64) return true;
      return v >= -(int64_t(1) << (w - 1)) && v <= (int64_t(1) << (w - 1)) - 1;
    }
    if (t.k == Ty::Float32)  // int literal in a float32 context: exact when |v| <= 2^24
      return v <= (int64_t(1) << 24) && v >= -(int64_t(1) << 24);
    return false;
  }

  static bool isNumLit(const Expr& e) {
    return e.kind == Expr::IntLit || e.kind == Expr::Int32Lit ||
           e.kind == Expr::CharLit || e.kind == Expr::FloatLit;
  }

  // A place: variable, field, index or deref chain rooted at a variable —
  // something whose address the IR generator can take.
  static bool isPlace(const Expr& e) {
    if (e.kind == Expr::Ident || e.kind == Expr::Deref) return true;
    if (e.kind == Expr::Field || e.kind == Expr::Index) return isPlace(*e.args[0]);
    return false;
  }

  Ty checkInner(Expr& e, const Ty* expect) {
    switch (e.kind) {
      case Expr::IntLit:
        if (expect && fitsLit(e.ival, *expect)) return *expect;
        return Ty::of(Ty::Int);
      case Expr::Int32Lit:
        if (expect && fitsLit(e.ival, *expect)) return *expect;
        return Ty::of(Ty::Int32);
      case Expr::CharLit:
        if (expect && expect->isInteger() && fitsLit(e.ival, *expect)) return *expect;
        return Ty::of(Ty::Byte);
      case Expr::FloatLit:
        if (expect && expect->k == Ty::Float32) return *expect;  // rounded at compile time
        return Ty::of(Ty::Float);
      case Expr::StrLit: return Ty::of(Ty::Str);
      case Expr::BoolLit: return Ty::of(Ty::Bool);
      case Expr::NothingLit: return Ty::of(Ty::Nothing);
      case Expr::NowhereLit:
        if (expect && expect->k == Ty::Ptr) return *expect;
        fail("E004", e.pos, "'nowhere' needs a pointer type from its context");
      case Expr::Ident: {
        const VarInfo* v = useVar(e.sval, e.pos);
        e.aliasOf = v->aliasOf;
        std::string r = aliasRoot(e.sval);
        e.borrow = (!r.empty() && isLocalVar(r)) ? r : "";
        return v->ty;
      }
      case Expr::Unary: {
        if (e.op == "addr") {
          Expr& o = *e.args[0];
          LV lv = lvalue(o);
          if (lv.seal)
            fail("E022", e.pos, "cannot take the address of '" + lv.root + "': it is a seal or parameter");
          // &local borrows the variable's storage; globals live for the whole run
          if (!lv.root.empty()) {
            VarInfo* rv = findVar(lv.root);
            if (rv && isLocalVar(lv.root) && rv->depth > 0) e.borrow = lv.root;
          }
          return Ty::ptrTo(lv.ty);
        }
        if (e.op == "bnot") {
          Ty t = check(*e.args[0], expect);
          if (!t.isInteger()) fail("E004", e.pos, "'bnot' needs an integer, found " + t.str());
          return t;
        }
        if (e.op == "not") {
          Ty t = check(*e.args[0]);
          if (t.k != Ty::Bool) fail("E004", e.pos, "'not' needs bool, found " + t.str());
          return t;
        }
        // unary '-': literals adapt to the expected type first
        if (isNumLit(*e.args[0])) {
          Ty t = check(*e.args[0], expect);
          if (t.isFloat() || (t.isInteger() && !t.isUnsigned())) return t;
          fail("E004", e.pos, "unary '-' needs a signed int or float, found " + t.str());
        }
        Ty t = check(*e.args[0]);
        if (t.k == Ty::Nothing) fail("E016", e.pos, "'nothing' cannot be used in arithmetic or comparison");
        if (!t.isFloat() && !(t.isInteger() && !t.isUnsigned()))
          fail("E004", e.pos, "unary '-' needs a signed int or float, found " + t.str());
        return t;
      }
      case Expr::Binary: return checkBinary(e);
      case Expr::Field: {
        checkFieldMoved(e);
        Ty b = check(*e.args[0]);
        Ty ft = fieldOf(b, e.sval, e.pos);
        e.borrow = borrowRootOf(*e.args[0], ft);
        return ft;
      }
      case Expr::Index: {
        Ty b = check(*e.args[0]);
        if (b.k == Ty::Arr) {
          if (!isPlace(*e.args[0]))
            fail("E023", e.pos, "cannot index a temporary array (store it in a variable first)");
          Ty i = check(*e.args[1]);
          if (i.k != Ty::Int) fail("E023", e.args[1]->pos, "index must be int, found " + i.str());
          Ty res = b.elem();
          if (res.k == Ty::Ptr) e.borrow = borrowRootOf(*e.args[0], res);
          return res;
        }
        if (b.k != Ty::Ptr && b.k != Ty::Slice) fail("E023", e.pos, "cannot index a value of type " + b.str());
        Ty i = check(*e.args[1]);
        if (i.k != Ty::Int) fail("E023", e.args[1]->pos, "index must be int, found " + i.str());
        Ty res = b.elem();
        // only bare-pointer elements are tracked as views of the base
        if (res.k == Ty::Ptr) e.borrow = borrowRootOf(*e.args[0], res);
        return res;
      }
      case Expr::Deref: {
        Ty b = check(*e.args[0]);
        if (b.k != Ty::Ptr) fail("E023", e.pos, "'^' needs a ptr, found " + b.str());
        return b.elem();
      }
      case Expr::Transfer: {
        if (!e.field.empty()) {
          // 'transfer m.f': move one field out of a unit-owned record
          // (a manifest, or a record received by transfer).
          VarInfo* v = findVar(e.sval);
          if (!v) fail("E017", e.pos, "unknown name '" + e.sval + "'");
          if (!isLocalVar(e.sval))
            fail("E030", e.pos, "cannot transfer a field of the global resource '" + e.sval + "'");
          if (v->custody == 2)
            failNote("E028", e.pos, "use of moved resource '" + e.sval + "'",
                     "'" + e.sval + "' was moved here", v->movePos);
          if (v->custody == 3)
            failNote("E029", e.pos, "use of released resource '" + e.sval + "'",
                     "'" + e.sval + "' was released here", v->releasePos);
          if (v->custody != 1 || v->ty.k != Ty::Rec)
            fail("E030", e.pos, "cannot transfer '" + e.sval + "." + e.field + "': '" + e.sval +
                   "' does not own its fields as a unit (it must be a manifest or received by transfer)");
          if (v->movedFields.count(e.field)) {
            auto fp = v->movedFieldPos.find(e.field);
            Pos where = fp != v->movedFieldPos.end() ? fp->second : v->declPos;
            failNote("E028", e.pos, "use of moved resource '" + e.sval + "." + e.field +
                       "' (ownership was transferred)",
                       "'" + e.sval + "." + e.field + "' was moved out here", where);
          }
          unsigned idx = 0;
          bool found = false;
          Ty ft;
          for (auto& [fn, t] : recs[v->ty.rec].fields) {
            if (fn == e.field) {
              ft = t;
              found = true;
              break;
            }
            idx++;
          }
          if (!found)
            fail("E008", e.pos, "record '" + v->ty.rec + "' has no field '" + e.field + "'");
          v->movedFields.insert(e.field);
          v->movedFieldPos[e.field] = e.pos;
          e.ival = idx;        // field index for the IR generator
          e.target = v->ty;    // the record type of the base
          return ft;
        }
        VarInfo* v = findVar(e.sval);
        if (!v) fail("E017", e.pos, "unknown name '" + e.sval + "'");
        if (!isLocalVar(e.sval))
          fail("E030", e.pos, "cannot transfer global resource '" + e.sval + "'");
        if (v->transit)
          fail("E030", e.pos, "cannot transfer borrowed resource '" + e.sval + "'");
        if (v && !v->aliasOf.empty())
          fail("E030", e.pos, "cannot transfer '" + e.sval + "': it is a plain copy of the owned resource '" +
                               v->aliasOf + "' (transfer '" + v->aliasOf + "' instead)");
        if (v->custody == 2)
          failNote("E028", e.pos, "use of moved resource '" + e.sval + "'",
                   "'" + e.sval + "' was moved here", v->movePos);
        if (v->custody == 3)
          failNote("E029", e.pos, "use of released resource '" + e.sval + "'",
                   "'" + e.sval + "' was released here", v->releasePos);
        if (v->custody == 4)
          fail("E030", e.pos, "cannot transfer borrowed resource '" + e.sval + "'");
        if (v->seal)
          fail("E030", e.pos, "cannot transfer immutable resource '" + e.sval + "'");
        v->custody = 2;
        v->movePos = e.pos;
        return v->ty;
      }
      case Expr::Convert: {
        Ty from = check(*e.args[0]);
        e.target = resolve(e.tr, false);
        if (!convertible(from, e.target))
          fail("E021", e.pos, "cannot convert " + from.str() + " to " + e.target.str());
        // ptr -> ptr keeps the borrow; ptr -> int launders it away (documented);
        // ptr<array<T,N>> -> slice<T> borrows the array (its view rules apply)
        if ((from.k == Ty::Ptr && (e.target.k == Ty::Ptr || e.target.k == Ty::Slice)))
          e.borrow = e.args[0]->borrow;
        return e.target;
      }
      case Expr::ArrayLit: {
        if (expect && expect->k == Ty::Arr) {
          if ((long long)e.args.size() != expect->n)
            fail("E004", e.pos, "array literal has " + std::to_string(e.args.size()) +
                   " element(s), expected " + std::to_string(expect->n));
          for (auto& el : e.args) check(*el, &expect->elem());
          return *expect;
        }
        if (e.args.empty())
          fail("E004", e.pos,
               "cannot infer the element type of an empty array literal (state the array type in the declaration)");
        Ty t0 = check(*e.args[0]);
        for (size_t i = 1; i < e.args.size(); ++i) {
          Ty ti = check(*e.args[i], &t0);
          if (ti != t0)
            fail("E004", e.args[i]->pos, "array literal mixes " + t0.str() + " and " + ti.str());
        }
        return Ty::arrayOf(t0, (long long)e.args.size());
      }
      case Expr::Make: {
        e.target = resolve(e.tr, false);
        if (e.target.k == Ty::Arr)
          fail("E004", e.pos, "cannot 'make' an array (arrays are values; declare one with a literal)");
        if (e.args.empty()) return Ty::ptrTo(e.target);
        Ty c = check(*e.args[0]);
        need(Ty::of(Ty::Int), c, e.args[0]->pos);
        return Ty::sliceOf(e.target);
      }
      case Expr::Call: {
        auto it = fns.find(e.sval);
        if (it == fns.end()) fail("E018", e.pos, "unknown function '" + e.sval + "'");
        FnInfo& fi = it->second;
        size_t total = fi.decl->params.size();
        if (e.args.size() < fi.nneed || e.args.size() > total)
          fail("E009", e.pos,
               "'" + e.sval + "' takes " + std::to_string(fi.nneed) +
                   (total > fi.nneed ? ".." + std::to_string(total) : "") + " argument(s), got " +
                   std::to_string(e.args.size()));
        for (size_t i = 0; i < e.args.size(); ++i) {
          const Ty& pt = fi.decl->params[i].ty;
          Ty a = check(*e.args[i], &pt);
          // array<T, N> decays to a borrowing slice<T> view at the call site
          if (!(pt.k == Ty::Slice && a.k == Ty::Arr && pt.elem() == a.elem()))
            need(pt, a, e.args[i]->pos);
        }
        // transit_mut exclusivity within one call: the owner of a mutable
        // borrow may not be borrowed again (mutably or immutably).
        std::map<std::string, Pos> mutRoots, immRoots;
        for (size_t i = 0; i < e.args.size() && i < fi.decl->params.size(); ++i) {
          const Param& pr = fi.decl->params[i];
          Expr& a = *e.args[i];
          // A make-born pointer handed to a ptr<T> parameter escapes: the
          // callee may store it (container pushes) or consume it.
          if (a.kind == Expr::Ident && a.ty.k == Ty::Ptr && pr.ty.k == Ty::Ptr) {
            VarInfo* av = findVar(a.sval);
            if (av && av->custody == 1 && isLocalVar(a.sval))
              ptrEscape[curFn].insert(a.sval);
          }
          if (pr.transit || pr.transitMut) {
            if (a.kind != Expr::Ident) {
              if (pr.transitMut)
                fail("E022", a.pos, "'transit_mut' needs a variable to borrow, found " + a.ty.str());
              continue;  // immutable borrow of a temporary: nothing to track
            }
            std::string r = aliasRoot(a.sval);
            if (r.empty()) r = a.sval;
            if (pr.transitMut) {
              if (mutRoots.count(r) || immRoots.count(r))
                fail("E032", a.pos, "conflicting mutable borrow of '" + r +
                       "' (a 'transit_mut' borrow must be exclusive)");
              mutRoots[r] = a.pos;
            } else {
              if (mutRoots.count(r))
                fail("E032", a.pos, "conflicting borrow of '" + r + "': it is mutably borrowed in this call");
              immRoots[r] = a.pos;
            }
            if (inAllGroup) groupUses.push_back({r, pr.transitMut, true, false, a.pos});
          } else if (inAllGroup && a.kind == Expr::Ident &&
                     (a.ty.k == Ty::Str || a.ty.k == Ty::Slice || a.ty.k == Ty::Rec)) {
            std::string r = aliasRoot(a.sval);
            if (r.empty()) r = a.sval;
            groupUses.push_back({r, false, false, true, a.pos});  // plain heap argument
          }
        }
        return fi.ret;
      }
      case Expr::Init: {
        std::vector<std::pair<std::string, Ty>> builtinStr;
        const std::vector<std::pair<std::string, Ty>>* fl = nullptr;
        if (e.sval == "str") {
          builtinStr = {{"ptr", Ty::ptrTo(Ty::of(Ty::Byte))}, {"len", Ty::of(Ty::Int)}};
          fl = &builtinStr;
        } else {
          auto it = recs.find(e.sval);
          if (it == recs.end()) fail("E001", e.pos, "unknown type '" + e.sval + "'");
          fl = &it->second.fields;
        }
        std::set<std::string> given;
        for (size_t i = 0; i < e.fields.size(); ++i) {
          const std::string& f = e.fields[i];
          Ty ft;
          bool found = false;
          for (auto& [n, t] : *fl)
            if (n == f) {
              ft = t;
              found = true;
            }
          if (!found) fail("E014", e.fieldPos[i], "'" + e.sval + "' has no field '" + f + "'");
          if (!given.insert(f).second) fail("E014", e.fieldPos[i], "field '" + f + "' initialized twice");
          Ty vt = check(*e.args[i], &ft);
          need(ft, vt, e.args[i]->pos);
        }
        std::string missing;
        for (auto& [n, t] : *fl)
          if (!given.count(n)) missing += (missing.empty() ? "" : ", ") + n;
        if (!missing.empty()) fail("E013", e.pos, "missing field(s) in '" + e.sval + "' initializer: " + missing);
        for (auto& a : e.args)
          if (!a->borrow.empty()) {
            e.borrow = a->borrow;  // the record view aliases the first borrowed field
            break;
          }
        if (e.sval == "str") return Ty::of(Ty::Str);
        Ty r;
        r.k = Ty::Rec;
        r.rec = e.sval;
        return r;
      }
    }
    fail("E017", e.pos, "internal: unhandled expression");
  }

  Ty checkBinary(Expr& e) {
    const std::string& op = e.op;
    Ty l, r;
    if (op == "==" || op == "!=") {
      if (e.args[0]->kind == Expr::NowhereLit) {
        r = check(*e.args[1]);
        l = check(*e.args[0], &r);
      } else if (isNumLit(*e.args[0]) && !isNumLit(*e.args[1])) {
        // a bare literal compares in the other operand's type
        r = check(*e.args[1]);
        l = check(*e.args[0], &r);
      } else if (isNumLit(*e.args[0]) && isNumLit(*e.args[1])) {
        // two literals keep their default types (the historical diagnostic)
        l = check(*e.args[0]);
        r = check(*e.args[1]);
      } else {
        l = check(*e.args[0]);
        r = check(*e.args[1], &l);
      }
    } else if (isNumLit(*e.args[0]) && !isNumLit(*e.args[1])) {
      r = check(*e.args[1]);
      l = check(*e.args[0], r.isNum() ? &r : nullptr);
    } else if (isNumLit(*e.args[1]) && !isNumLit(*e.args[0])) {
      l = check(*e.args[0]);
      r = check(*e.args[1], l.isNum() ? &l : nullptr);
    } else {
      l = check(*e.args[0]);
      r = check(*e.args[1]);
    }
    if (l.k == Ty::Nothing || r.k == Ty::Nothing)
      fail("E016", e.pos, "'nothing' cannot be used in arithmetic or comparison");
    auto bothNum = [&]() {
      if (l != r || !l.isNum())
        fail("E004", e.pos, "'" + op + "' needs two numbers of the same type, found " + l.str() + " and " + r.str());
    };
    if (op == "and" || op == "or") {
      if (l.k != Ty::Bool || r.k != Ty::Bool)
        fail("E004", e.pos, "'" + op + "' needs bool operands, found " + l.str() + " and " + r.str());
      return Ty::of(Ty::Bool);
    }
    if (op == "band" || op == "bor" || op == "bxor" || op == "shl" || op == "shr") {
      if (l != r || !l.isInteger())
        fail("E004", e.pos, "'" + op + "' needs two integers of the same type, found " + l.str() + " and " + r.str());
      return l;
    }
    if (op == "+" || op == "-" || op == "*" || op == "/" || op == "%") {
      bothNum();
      return l;
    }
    if (op == "==" || op == "!=") {
      if (l != r) fail("E004", e.pos, "cannot compare " + l.str() + " with " + r.str());
      if (l.k == Ty::Rec || l.k == Ty::Slice)
        fail("E004", e.pos, l.str() + " values cannot be compared with '" + op + "'");
      return Ty::of(Ty::Bool);
    }
    bothNum();  // < > <= >=
    return Ty::of(Ty::Bool);
  }
};

// ============================================================================
// CodeGen — LLVM IR
// ============================================================================

namespace {
struct Stats {
  int n = 0;
  bool loop = false, call = false;
};
void walkE(const Expr& e, Stats& st) {
  if (e.kind == Expr::Call) st.call = true;
  for (auto& a : e.args) walkE(*a, st);
}
void walkS(const Stmt& s, Stats& st) {
  st.n++;
  if (s.kind == Stmt::Loop || s.kind == Stmt::Route || s.kind == Stmt::Repeat ||
      s.kind == Stmt::Until || s.kind == Stmt::Cycle)
    st.loop = true;
  if (s.e1) walkE(*s.e1, st);
  if (s.lhs) walkE(*s.lhs, st);
  std::function<void(const CheckReq&)> walkR = [&](const CheckReq& r) {
    if (r.isGroup) {
      for (auto& q : r.group) walkR(q);
    } else if (r.expr) {
      walkE(*r.expr, st);
    }
  };
  for (auto& r : s.reqs) walkR(r);
  for (auto& c : s.body) walkS(*c, st);
  for (auto& c : s.elseBody) walkS(*c, st);
}
}  // namespace

class CodeGen {
 public:
  bool checked = true;  // slice bounds checks
  bool fastMath = false;  // --fast-math: relaxed float transforms (v1.7)
  bool usesThreads = false;  // a 'dispatch ALL' group was compiled: link with -pthread
  int thunkCount = 0;

  CodeGen(Sema& s, Program& p) : S(s), P(p) {}

  std::unique_ptr<ll::Module> run(const std::string& moduleName, const ll::DataLayout& dl) {
    mod = std::make_unique<ll::Module>(moduleName, ctx);
    mod->setDataLayout(dl);
    fat = ll::StructType::get(ctx, {b.getPtrTy(), b.getInt64Ty()});
    if (fastMath) b.setFastMathFlags(ll::FastMathFlags::getFast());

    // record layouts (by-value dependencies first)
    for (auto& [name, info] : S.recs) recTy[name] = ll::StructType::create(ctx, "rec." + name);
    std::set<std::string> defined;
    for (auto& [name, info] : S.recs) defineRec(name, defined);

    // function declarations (static call graph: all signatures known up front)
    for (auto& f : P.fns) {
      std::vector<ll::Type*> pts;
      for (auto& pr : f.params)
        pts.push_back(pr.transitMut ? b.getPtrTy() : lt(pr.ty));  // transit_mut borrows by reference
      auto* ft = ll::FunctionType::get(lt(f.retTy), pts, false);
      if (f.isExtern) {
        callee[f.name] = mod->getOrInsertFunction(f.name, ft);
        continue;
      }
      auto* fn = f.isExport
          ? ll::Function::Create(ft, ll::Function::ExternalLinkage, f.name, *mod)
          : ll::Function::Create(ft, ll::Function::InternalLinkage, "truck." + f.name, *mod);
      fn->addFnAttr(ll::Attribute::NoUnwind);
      size_t i = 0;
      for (auto& a : fn->args()) a.setName(f.params[i++].name);
      callee[f.name] = ll::FunctionCallee(fn);
      userFn[f.name] = fn;

      Stats st;
      for (auto& s : f.body) walkS(*s, st);
      if (f.name != "main" && st.n <= 4 && !st.loop && !st.call)
        fn->addFnAttr(ll::Attribute::AlwaysInline);
      else if (st.n <= 12)
        fn->addFnAttr(ll::Attribute::InlineHint);
    }

    // globals
    for (auto& g : P.globals) {
      auto* t = lt(g->ty);
      gvars[g->name] = new ll::GlobalVariable(*mod, t, false, ll::GlobalValue::InternalLinkage,
                                              ll::Constant::getNullValue(t), "truck.g." + g->name);
      // provably-heap globals are disposed of when the program exits
      if ((g->ty.k == Ty::Ptr || g->ty.k == Ty::Slice) && g->e1->kind == Expr::Make)
        ownFlag(g->name, g->ty, true);
    }
    ll::Function* init = nullptr;
    if (!P.globals.empty()) {
      init = ll::Function::Create(ll::FunctionType::get(b.getVoidTy(), false), ll::Function::InternalLinkage,
                                  "truck.init", *mod);
      cur = init;
      scopes.clear();
      b.SetInsertPoint(ll::BasicBlock::Create(ctx, "entry", init));
      for (auto& g : P.globals) b.CreateStore(genExpr(*g->e1), gvars[g->name]);
      b.CreateRetVoid();
    }

    for (auto& f : P.fns)
      if (!f.isExtern) genFn(f);

    // C entry point
    bool withArgs = !S.fns.at("main").decl->params.empty();
    ll::Function* mainFn;
    if (withArgs)
      mainFn = ll::Function::Create(ll::FunctionType::get(b.getInt32Ty(), {b.getInt32Ty(), b.getPtrTy()}, false),
                                    ll::Function::ExternalLinkage, "main", *mod);
    else
      mainFn = ll::Function::Create(ll::FunctionType::get(b.getInt32Ty(), false), ll::Function::ExternalLinkage,
                                    "main", *mod);
    cur = mainFn;  // exit-cleanup helpers below create blocks in `cur`
    b.SetInsertPoint(ll::BasicBlock::Create(ctx, "entry", mainFn));
    if (init) b.CreateCall(init);
    ll::Value* r;
    if (withArgs) {
      std::vector<ll::Value*> as;
      for (auto& a : mainFn->args()) as.push_back(&a);
      r = b.CreateCall(callee.at("main"), as);
    } else {
      r = b.CreateCall(callee.at("main"));
    }
    emitGlobalCleanups();  // LCS: provably-heap globals are disposed of at exit
    if (S.fns.at("main").ret.k == Ty::Int)
      b.CreateRet(b.CreateTrunc(r, b.getInt32Ty()));  // int main -> exit code
    else
      b.CreateRet(b.getInt32(0));
    return std::move(mod);
  }

 private:
  ll::LLVMContext ctx;
  std::unique_ptr<ll::Module> mod;
  ll::IRBuilder<> b{ctx};
  Sema& S;
  Program& P;
  ll::StructType* fat = nullptr;  // { ptr, i64 } — str and slice<T>
  std::map<std::string, ll::StructType*> recTy;
  std::map<std::string, ll::FunctionCallee> callee;
  std::map<std::string, ll::Function*> userFn;
  std::map<std::string, ll::GlobalVariable*> gvars;
  std::vector<std::map<std::string, ll::Value*>> scopes;
  struct LoopCtx {
    ll::BasicBlock* brk;
    ll::BasicBlock* cont;
    size_t cleanupDepth;
  };
  std::vector<LoopCtx> loops;
  // LCS: resources that must be freed when their scope ends
  struct Cleanup {
    ll::Value* slot;
    Ty ty;
    ll::AllocaInst* owned;
  };
  std::vector<std::vector<Cleanup>> cleanups;
  std::map<std::string, std::vector<std::pair<size_t, size_t>>> cleanupByName;
  // LCS: exit-time disposal for globals whose value is provably heap-backed
  std::map<std::string, ll::GlobalVariable*> ownFlags;
  std::map<std::string, Ty> ownTys;
  std::string curFnName;  // for Sema queries during codegen
  ll::Function* cur = nullptr;
  ll::Function* streqFn = nullptr;

 public:
  ll::LLVMContext& context() { return ctx; }

 private:
  void defineRec(const std::string& n, std::set<std::string>& done) {
    if (!done.insert(n).second) return;
    std::vector<ll::Type*> fts;
    for (auto& [fname, ft] : S.recs.at(n).fields) {
      if (ft.k == Ty::Rec) defineRec(ft.rec, done);
      fts.push_back(lt(ft));
    }
    recTy[n]->setBody(fts);
  }

  ll::Type* lt(const Ty& t) {
    switch (t.k) {
      case Ty::Int: return b.getInt64Ty();
      case Ty::Int32: return b.getInt32Ty();
      case Ty::Byte: return b.getInt8Ty();
      case Ty::Float: return b.getDoubleTy();
      case Ty::Str:
      case Ty::Slice: return fat;
      case Ty::Bool: return b.getInt1Ty();
      case Ty::Void: return b.getVoidTy();
      case Ty::Nothing: return b.getInt8Ty();
      case Ty::Rec: return recTy.at(t.rec);
      case Ty::Ptr: return b.getPtrTy();
      case Ty::Int8: return b.getInt8Ty();
      case Ty::Int16:
      case Ty::Uint16: return b.getInt16Ty();
      case Ty::Uint32: return b.getInt32Ty();
      case Ty::Uint64: return b.getInt64Ty();
      case Ty::Float32: return b.getFloatTy();
      case Ty::Arr: return ll::ArrayType::get(lt(t.elem()), (uint64_t)t.n);
    }
    return nullptr;
  }

  ll::StructType* aggTy(const Ty& t) { return t.k == Ty::Rec ? recTy.at(t.rec) : fat; }

  unsigned fieldIndex(const Ty& base, const std::string& f) {
    if (base.k != Ty::Rec) return f == "ptr" ? 0 : 1;
    auto& fs = S.recs.at(base.rec).fields;
    for (unsigned i = 0; i < fs.size(); ++i)
      if (fs[i].first == f) return i;
    return 0;
  }

  ll::AllocaInst* entryAlloca(ll::Type* t, const std::string& n) {
    ll::IRBuilder<> tb(&cur->getEntryBlock(), cur->getEntryBlock().begin());
    return tb.CreateAlloca(t, nullptr, n);
  }

  ll::Value* slot(const std::string& n) {
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
      auto f = it->find(n);
      if (f != it->end()) return f->second;
    }
    return gvars.at(n);
  }

  bool isLocalSlot(const std::string& n) {
    for (auto& sc : scopes)
      if (sc.count(n)) return true;
    return false;
  }

  // ---- LCS: exit-time disposal of provably-heap globals ----
  ll::GlobalVariable* ownFlag(const std::string& n, const Ty& ty, bool initOwned) {
    auto it = ownFlags.find(n);
    if (it != ownFlags.end()) return it->second;
    auto* g = new ll::GlobalVariable(*mod, b.getInt1Ty(), false, ll::GlobalValue::InternalLinkage,
                                     initOwned ? ll::ConstantInt::get(b.getInt1Ty(), 1)
                                               : ll::ConstantInt::get(b.getInt1Ty(), 0),
                                     "truck.own." + n);
    ownFlags[n] = g;
    ownTys[n] = ty;
    return g;
  }
  // The old value of a heap global is disposed of right here when the global
  // is reassigned; the exit cleanup then covers only the current value.
  void disposeGlobalOld(const std::string& n, const Ty& ty, bool reowned) {
    ll::GlobalVariable* f = ownFlag(n, ty, false);
    ll::Value* owned = b.CreateLoad(b.getInt1Ty(), f);
    auto* freeB = ll::BasicBlock::Create(ctx, "g.free", cur);
    auto* nextB = ll::BasicBlock::Create(ctx, "g.next", cur);
    b.CreateCondBr(owned, freeB, nextB);
    b.SetInsertPoint(freeB);
    ll::Value* old = b.CreateLoad(lt(ty), gvars.at(n));
    if (ty.k == Ty::Slice) old = b.CreateExtractValue(old, 0);
    b.CreateCall(rtFree(), {old});
    b.CreateBr(nextB);
    b.SetInsertPoint(nextB);
    b.CreateStore(reowned ? ll::ConstantInt::get(b.getInt1Ty(), 1) : ll::ConstantInt::get(b.getInt1Ty(), 0), f);
  }
  void emitGlobalCleanups() {
    for (auto& [n, f] : ownFlags) {
      const Ty& ty = ownTys.at(n);
      ll::Value* owned = b.CreateLoad(b.getInt1Ty(), f);
      auto* freeB = ll::BasicBlock::Create(ctx, "gexit.free", cur);
      auto* nextB = ll::BasicBlock::Create(ctx, "gexit.next", cur);
      b.CreateCondBr(owned, freeB, nextB);
      b.SetInsertPoint(freeB);
      ll::Value* v = b.CreateLoad(lt(ty), gvars.at(n));
      if (ty.k == Ty::Slice) v = b.CreateExtractValue(v, 0);
      b.CreateCall(rtFree(), {v});
      b.CreateBr(nextB);
      b.SetInsertPoint(nextB);
    }
  }

  void startDead() { b.SetInsertPoint(ll::BasicBlock::Create(ctx, "dead", cur)); }

  // ---- LCS cleanup ----
  void pushCleanupScope() { cleanups.emplace_back(); }
  void popCleanupScope() {
    size_t d = cleanups.size() - 1;
    for (auto it = cleanupByName.begin(); it != cleanupByName.end();) {
      auto& v = it->second;
      v.erase(std::remove_if(v.begin(), v.end(),
                             [d](const std::pair<size_t, size_t>& p) { return p.first == d; }),
              v.end());
      if (v.empty())
        it = cleanupByName.erase(it);
      else
        ++it;
    }
    cleanups.pop_back();
  }
  void addCleanupEntry(const std::string& name, ll::Value* slot, Ty ty) {
    auto* flag = entryAlloca(b.getInt1Ty(), "own." + name);
    b.CreateStore(b.getInt1(true), flag);
    cleanups.back().push_back(Cleanup{slot, ty, flag});
    cleanupByName[name].push_back({cleanups.size() - 1, cleanups.back().size() - 1});
  }
  // One cleanup entry reachable under two names: 'm.f' (the field itself, for
  // 'transfer m.f') and 'm' (the unit, for release / whole transfers).
  void addCleanupEntryDuo(const std::string& dotted, const std::string& base, ll::Value* slot, Ty ty) {
    auto* flag = entryAlloca(b.getInt1Ty(), "own." + dotted);
    b.CreateStore(b.getInt1(true), flag);
    cleanups.back().push_back(Cleanup{slot, ty, flag});
    std::pair<size_t, size_t> idx{cleanups.size() - 1, cleanups.back().size() - 1};
    cleanupByName[dotted].push_back(idx);
    cleanupByName[base].push_back(idx);
  }
  void registerCleanup(const std::string& name, ll::Value* slot, Ty ty) {
    auto it = cleanupByName.find(name);
    if (it != cleanupByName.end() && !it->second.empty()) {
      Cleanup& c = cleanups[it->second.front().first][it->second.front().second];
      c.slot = slot;
      c.ty = ty;
      b.CreateStore(b.getInt1(true), c.owned);
      return;
    }
    addCleanupEntry(name, slot, ty);
  }
  void registerCleanupField(const std::string& name, ll::Value* slot, Ty ty) {
    addCleanupEntry(name, slot, ty);
  }
  void markReleased(const std::string& name) {
    auto it = cleanupByName.find(name);
    if (it == cleanupByName.end()) return;
    for (auto& idx : it->second) {
      Cleanup& c = cleanups[idx.first][idx.second];
      b.CreateStore(b.getInt1(false), c.owned);
    }
  }
  bool hasCleanup(const std::string& name) const {
    auto it = cleanupByName.find(name);
    return it != cleanupByName.end() && !it->second.empty();
  }
  void emitCleanupEntry(Cleanup& c) {
    ll::Value* owned = b.CreateLoad(b.getInt1Ty(), c.owned);
    auto* freeB = ll::BasicBlock::Create(ctx, "cleanup.free", cur);
    auto* nextB = ll::BasicBlock::Create(ctx, "cleanup.next", cur);
    b.CreateCondBr(owned, freeB, nextB);
    b.SetInsertPoint(freeB);
    ll::Value* v = b.CreateLoad(lt(c.ty), c.slot);
    if (c.ty.k == Ty::Slice) v = b.CreateExtractValue(v, 0);
    b.CreateCall(rtFree(), {v});
    b.CreateBr(nextB);
    b.SetInsertPoint(nextB);
  }
  void emitCleanupName(const std::string& name) {
    auto it = cleanupByName.find(name);
    if (it == cleanupByName.end()) return;
    for (auto& idx : it->second) {
      Cleanup& c = cleanups[idx.first][idx.second];
      emitCleanupEntry(c);
      b.CreateStore(b.getInt1(false), c.owned);
    }
  }
  void registerRecordCleanup(const std::string& name, ll::Value* base, const std::string& rec) {
    auto& info = S.recs.at(rec);
    for (size_t i = 0; i < info.fields.size(); ++i) {
      const Ty& ft = info.fields[i].second;
      if (ft.k == Ty::Ptr || ft.k == Ty::Slice) {
        ll::Value* fp = b.CreateStructGEP(recTy.at(rec), base, i);
        addCleanupEntryDuo(name + "." + info.fields[i].first, name, fp, ft);
      }
    }
  }
  void emitCleanups(size_t fromDepth) {
    for (size_t d = cleanups.size(); d-- > fromDepth;) {
      auto& list = cleanups[d];
      for (size_t i = list.size(); i-- > 0;) emitCleanupEntry(list[i]);
    }
  }

  // continue only if `ok`, otherwise trap
  void trapUnless(ll::Value* ok) {
    auto* okB = ll::BasicBlock::Create(ctx, "ok", cur);
    auto* trapB = ll::BasicBlock::Create(ctx, "trap", cur);
    b.CreateCondBr(ok, okB, trapB);
    b.SetInsertPoint(trapB);
    std::vector<ll::Type*> noT;
    std::vector<ll::Value*> noA;
    b.CreateIntrinsic(ll::Intrinsic::trap, noT, noA);
    b.CreateUnreachable();
    b.SetInsertPoint(okB);
  }

  ll::FunctionCallee rtCalloc() {
    return mod->getOrInsertFunction("calloc", ll::FunctionType::get(b.getPtrTy(), {b.getInt64Ty(), b.getInt64Ty()}, false));
  }
  ll::FunctionCallee rtFree() {
    return mod->getOrInsertFunction("free", ll::FunctionType::get(b.getVoidTy(), {b.getPtrTy()}, false));
  }
  ll::FunctionCallee rtMemcmp() {
    return mod->getOrInsertFunction(
        "memcmp", ll::FunctionType::get(b.getInt32Ty(), {b.getPtrTy(), b.getPtrTy(), b.getInt64Ty()}, false));
  }

  // internal helper: content equality of two { ptr, len } strings
  ll::Function* getStrEq() {
    if (streqFn) return streqFn;
    auto* ft = ll::FunctionType::get(b.getInt1Ty(), {fat, fat}, false);
    streqFn = ll::Function::Create(ft, ll::Function::InternalLinkage, "truck.streq", *mod);
    streqFn->addFnAttr(ll::Attribute::NoUnwind);
    streqFn->addFnAttr(ll::Attribute::InlineHint);
    ll::IRBuilder<> hb(ctx);
    auto* entry = ll::BasicBlock::Create(ctx, "entry", streqFn);
    auto* nonEmpty = ll::BasicBlock::Create(ctx, "ne", streqFn);
    auto* cmp = ll::BasicBlock::Create(ctx, "cmp", streqFn);
    auto* yes = ll::BasicBlock::Create(ctx, "yes", streqFn);
    auto* no = ll::BasicBlock::Create(ctx, "no", streqFn);
    auto it = streqFn->arg_begin();
    ll::Value* a = &*it++;
    ll::Value* c = &*it;
    hb.SetInsertPoint(entry);
    ll::Value* la = hb.CreateExtractValue(a, 1);
    ll::Value* lb = hb.CreateExtractValue(c, 1);
    hb.CreateCondBr(hb.CreateICmpEQ(la, lb), nonEmpty, no);
    hb.SetInsertPoint(nonEmpty);
    hb.CreateCondBr(hb.CreateICmpEQ(la, hb.getInt64(0)), yes, cmp);
    hb.SetInsertPoint(cmp);
    ll::Value* r = hb.CreateCall(rtMemcmp(), {hb.CreateExtractValue(a, 0), hb.CreateExtractValue(c, 0), la});
    hb.CreateRet(hb.CreateICmpEQ(r, hb.getInt32(0)));
    hb.SetInsertPoint(yes);
    hb.CreateRet(hb.getInt1(true));
    hb.SetInsertPoint(no);
    hb.CreateRet(hb.getInt1(false));
    return streqFn;
  }

  // ---- functions ----
  void genFn(FnDecl& d) {
    cur = userFn.at(d.name);
    curFnName = d.name;
    scopes.clear();
    loops.clear();
    cleanups.clear();
    cleanupByName.clear();
    scopes.emplace_back();
    cleanups.emplace_back();
    b.SetInsertPoint(ll::BasicBlock::Create(ctx, "entry", cur));
    size_t i = 0;
    for (auto& a : cur->args()) {
      if (d.params[i].transitMut) {
        scopes.back()[d.params[i].name] = &a;  // the slot is the borrowed storage itself
      } else {
        auto* al = entryAlloca(a.getType(), d.params[i].name);
        b.CreateStore(&a, al);
        scopes.back()[d.params[i].name] = al;
      }
      ++i;
    }
    genStmts(d.body);
    if (d.retTy.k == Ty::Void) {
      emitCleanups(0);
      b.CreateRetVoid();
    } else {
      b.CreateUnreachable();  // only dead blocks end here (Sema verified every path delivers)
    }
    cleanups.clear();
    cleanupByName.clear();
  }

  void genStmts(std::vector<StmtP>& v) {
    for (auto& s : v) genStmt(*s);
  }
  void genBlock(std::vector<StmtP>& v) {
    scopes.emplace_back();
    cleanups.emplace_back();
    genStmts(v);
    emitCleanups(cleanups.size() - 1);
    popCleanupScope();
    scopes.pop_back();
  }

  // ---- LVC: checklists ----

  ll::Value* strConst(const std::string& s) {
    auto* gv = b.CreateGlobalString(s, ".chk.name", 0, mod.get());
    std::vector<ll::Constant*> parts = {gv, ll::ConstantInt::get(b.getInt64Ty(), s.size())};
    return ll::ConstantStruct::get(fat, parts);
  }

  ll::Value* genGroup(const CheckReq& g) {
    auto* gp = entryAlloca(b.getInt64Ty(), "chk.grouppassed");
    auto* gf = entryAlloca(b.getInt64Ty(), "chk.groupfailed");
    b.CreateStore(b.getInt64(0), gp);
    b.CreateStore(b.getInt64(0), gf);
    for (auto& r : g.group) {
      ll::Value* rv = r.isGroup ? genGroup(r) : genExpr(*r.expr);
      b.CreateStore(b.CreateAdd(b.CreateLoad(b.getInt64Ty(), gp), b.CreateZExt(rv, b.getInt64Ty())), gp);
      b.CreateStore(b.CreateAdd(b.CreateLoad(b.getInt64Ty(), gf),
                                b.CreateZExt(b.CreateNot(rv), b.getInt64Ty())),
                    gf);
    }
    ll::Value* pv = b.CreateLoad(b.getInt64Ty(), gp);
    ll::Value* fv = b.CreateLoad(b.getInt64Ty(), gf);
    if (g.policy == 0) return b.CreateICmpEQ(fv, b.getInt64(0));
    if (g.policy == 1) return b.CreateICmpNE(pv, b.getInt64(0));
    return b.CreateICmpEQ(pv, b.getInt64(0));
  }

  void genCheck(Stmt& s) {
    size_t n = s.reqs.size();
    auto* passedAl = entryAlloca(b.getInt64Ty(), "chk.passed");
    auto* failedAl = entryAlloca(b.getInt64Ty(), "chk.failed");
    auto* arrTy = ll::ArrayType::get(recTy.at("CheckFailure"), n);
    auto* failsAl = entryAlloca(arrTy, "chk.fails");
    b.CreateStore(b.getInt64(0), passedAl);
    b.CreateStore(b.getInt64(0), failedAl);

    for (size_t i = 0; i < n; ++i) {
      CheckReq& r = s.reqs[i];
      ll::Value* rv = r.isGroup ? genGroup(r) : genExpr(*r.expr);
      b.CreateStore(b.CreateAdd(b.CreateLoad(b.getInt64Ty(), passedAl),
                                b.CreateZExt(rv, b.getInt64Ty())),
                    passedAl);
      auto* okB = ll::BasicBlock::Create(ctx, "chk.ok", cur);
      auto* failB = ll::BasicBlock::Create(ctx, "chk.fail", cur);
      b.CreateCondBr(rv, okB, failB);
      b.SetInsertPoint(failB);
      ll::Value* fi = b.CreateLoad(b.getInt64Ty(), failedAl);
      ll::Value* fp = b.CreateInBoundsGEP(arrTy, failsAl, {b.getInt64(0), fi});
      b.CreateStore(strConst(r.name), b.CreateStructGEP(recTy.at("CheckFailure"), fp, 0));
      b.CreateStore(b.getInt64((uint64_t)i), b.CreateStructGEP(recTy.at("CheckFailure"), fp, 1));
      b.CreateStore(b.CreateAdd(fi, b.getInt64(1)), failedAl);
      b.CreateBr(okB);
      b.SetInsertPoint(okB);
    }

    ll::Value* pv = b.CreateLoad(b.getInt64Ty(), passedAl);
    ll::Value* fv = b.CreateLoad(b.getInt64Ty(), failedAl);
    ll::Value* tv = b.getInt64((uint64_t)n);
    auto* crTy = recTy.at("CheckResult");
    ll::Value* agg = ll::UndefValue::get(crTy);
    agg = b.CreateInsertValue(agg, tv, 0);
    agg = b.CreateInsertValue(agg, pv, 1);
    agg = b.CreateInsertValue(agg, fv, 2);
    ll::Value* fptr = b.CreateInBoundsGEP(arrTy, failsAl, {b.getInt64(0), b.getInt64(0)});
    ll::Value* slice = ll::UndefValue::get(fat);
    slice = b.CreateInsertValue(slice, fptr, 0);
    slice = b.CreateInsertValue(slice, fv, 1);
    agg = b.CreateInsertValue(agg, slice, 3);
    auto* resAl = entryAlloca(crTy, "chk.result");
    b.CreateStore(agg, resAl);

    ll::Value* ok;
    if (s.policy == 0) ok = b.CreateICmpEQ(fv, b.getInt64(0));
    else if (s.policy == 1) ok = b.CreateICmpNE(pv, b.getInt64(0));
    else ok = b.CreateICmpEQ(pv, b.getInt64(0));

    auto* passedB = s.hasPassed ? ll::BasicBlock::Create(ctx, "chk.passed", cur) : nullptr;
    auto* failedB = s.hasElse ? ll::BasicBlock::Create(ctx, "chk.failed", cur) : nullptr;
    auto* endB = ll::BasicBlock::Create(ctx, "chk.end", cur);
    if (s.hasPassed && s.hasElse) b.CreateCondBr(ok, passedB, failedB);
    else if (s.hasPassed) b.CreateCondBr(ok, passedB, endB);
    else if (s.hasElse) b.CreateCondBr(ok, endB, failedB);
    else b.CreateBr(endB);
    if (s.hasPassed) {
      b.SetInsertPoint(passedB);
      scopes.emplace_back();
      cleanups.emplace_back();
      scopes.back()["result"] = resAl;
      genStmts(s.body);
      emitCleanups(cleanups.size() - 1);
      popCleanupScope();
      scopes.pop_back();
      b.CreateBr(endB);
    }
    if (s.hasElse) {
      b.SetInsertPoint(failedB);
      scopes.emplace_back();
      cleanups.emplace_back();
      scopes.back()["result"] = resAl;
      genStmts(s.elseBody);
      emitCleanups(cleanups.size() - 1);
      popCleanupScope();
      scopes.pop_back();
      b.CreateBr(endB);
    }
    b.SetInsertPoint(endB);
  }

  void genStmt(Stmt& s) {
    switch (s.kind) {
      case Stmt::Bind: {
        bool owns = s.e1->kind == Expr::Make || s.e1->kind == Expr::Transfer;
        // A plain copy keeps the source as the owner (it stays registered for
        // cleanup); only make/transfer create a new cleanup duty here. Both
        // cargo and seal bindings dispose of their resource automatically.
        ll::Value* v = genExpr(*s.e1);
        auto* a = entryAlloca(lt(s.ty), s.name);
        b.CreateStore(v, a);
        scopes.back()[s.name] = a;
        // seal buffers in functions that deliver calls keep manual disposal;
        // bindings whose pointer escapes through ptr arguments too
        bool sealLoose = s.isSeal && S.sealLoose(curFnName);
        bool escapes = S.ptrEscapes(curFnName, s.name);
        if (owns && !sealLoose && !escapes && (s.ty.k == Ty::Ptr || s.ty.k == Ty::Slice))
          registerCleanup(s.name, a, s.ty);
        else if (owns && !sealLoose && !escapes && s.ty.k == Ty::Rec)
          registerRecordCleanup(s.name, a, s.ty.rec);
        break;
      }
      case Stmt::Deliver: {
        if (s.e1) {
          ll::Value* rv = genExpr(*s.e1);
          if (!s.e1->moveRoot.empty()) markReleased(s.e1->moveRoot);  // ownership left this frame
          emitCleanups(0);
          b.CreateRet(rv);
        } else {
          emitCleanups(0);
          b.CreateRetVoid();
        }
        startDead();
        break;
      }
      case Stmt::Drop: {
        if (s.e1->kind == Expr::Ident) markReleased(s.e1->sval);
        ll::Value* p = genExpr(*s.e1);
        if (s.e1->ty.k == Ty::Slice) p = b.CreateExtractValue(p, 0);
        b.CreateCall(rtFree(), {p});
        break;
      }
      case Stmt::If: {
        ll::Value* c = genExpr(*s.e1);
        auto* thenB = ll::BasicBlock::Create(ctx, "if.then", cur);
        auto* elseB = s.hasElse ? ll::BasicBlock::Create(ctx, "if.else", cur) : nullptr;
        auto* endB = ll::BasicBlock::Create(ctx, "if.end", cur);
        b.CreateCondBr(c, thenB, elseB ? elseB : endB);
        b.SetInsertPoint(thenB);
        genBlock(s.body);
        b.CreateBr(endB);
        if (elseB) {
          b.SetInsertPoint(elseB);
          genBlock(s.elseBody);
          b.CreateBr(endB);
        }
        b.SetInsertPoint(endB);
        break;
      }
      case Stmt::Loop: {
        auto* bodyB = ll::BasicBlock::Create(ctx, "loop.body", cur);
        auto* endB = ll::BasicBlock::Create(ctx, "loop.end", cur);
        if (s.e1) {
          auto* headB = ll::BasicBlock::Create(ctx, "loop.head", cur);
          b.CreateBr(headB);
          b.SetInsertPoint(headB);
          b.CreateCondBr(genExpr(*s.e1), bodyB, endB);
          loops.push_back({endB, headB, cleanups.size()});
          b.SetInsertPoint(bodyB);
          genBlock(s.body);
          b.CreateBr(headB);
        } else {
          b.CreateBr(bodyB);
          loops.push_back({endB, bodyB, cleanups.size()});
          b.SetInsertPoint(bodyB);
          genBlock(s.body);
          b.CreateBr(bodyB);
        }
        loops.pop_back();
        b.SetInsertPoint(endB);
        break;
      }
      case Stmt::Break:
      case Stmt::Abort:
        emitCleanups(loops.back().cleanupDepth);
        b.CreateBr(loops.back().brk);
        startDead();
        break;
      case Stmt::Continue:
      case Stmt::Skip:
      case Stmt::Handoff:
        emitCleanups(loops.back().cleanupDepth);
        b.CreateBr(loops.back().cont);
        startDead();
        break;
      case Stmt::Check:
        genCheck(s);
        break;
      case Stmt::Release: {
        if (s.e1->ty.k == Ty::Rec && s.e1->kind == Expr::Ident) {
          emitCleanupName(s.e1->sval);
        } else if (s.e1->ty.k == Ty::Ptr || s.e1->ty.k == Ty::Slice) {
          if (s.e1->kind == Expr::Ident) markReleased(s.e1->sval);
          ll::Value* p = genExpr(*s.e1);
          if (s.e1->ty.k == Ty::Slice) p = b.CreateExtractValue(p, 0);
          b.CreateCall(rtFree(), {p});
        }
        break;
      }
      case Stmt::Warehouse:
        genBlock(s.body);
        break;
      case Stmt::Group:
        if (s.policy == 0) genBlock(s.body);
        else genDispatchAll(s);
        break;
      case Stmt::Manifest: {
        auto* ty = recTy.at(s.name);
        auto* a = entryAlloca(ty, s.name);
        scopes.back()[s.name] = a;
        size_t i = 0;
        for (auto& m : s.body) {
          if (m->kind != Stmt::Bind) continue;
          ll::Value* v = genExpr(*m->e1);
          ll::Value* fp = b.CreateStructGEP(ty, a, i);
          b.CreateStore(v, fp);
          if (m->ty.k == Ty::Ptr || m->ty.k == Ty::Slice)
            addCleanupEntryDuo(s.name + "." + m->name, s.name, fp, m->ty);
          ++i;
        }
        break;
      }
      case Stmt::Route: {
        // the collection is read once, before the first iteration
        ll::Value* data, *len;
        if (s.e1->ty.k == Ty::Arr) {  // iterate an array without copying it
          ll::Value* p = genAddr(*s.e1);
          data = b.CreateInBoundsGEP(lt(s.e1->ty.elem()), p, b.getInt64(0));
          len = b.getInt64((uint64_t)s.e1->ty.n);
        } else {
          ll::Value* coll = genExpr(*s.e1);
          data = b.CreateExtractValue(coll, 0);
          len = b.CreateExtractValue(coll, 1);
        }
        bool isStr = s.e1->ty.k == Ty::Str;
        Ty itemTy = isStr ? Ty::of(Ty::Byte) : s.e1->ty.elem();
        auto* idxAl = entryAlloca(b.getInt64Ty(), "route.i");
        auto* itemAl = entryAlloca(lt(itemTy), "route.item");
        b.CreateStore(b.getInt64(0), idxAl);
        auto* headB = ll::BasicBlock::Create(ctx, "route.head", cur);
        auto* bodyB = ll::BasicBlock::Create(ctx, "route.body", cur);
        auto* incB = ll::BasicBlock::Create(ctx, "route.inc", cur);
        auto* endB = ll::BasicBlock::Create(ctx, "route.end", cur);
        b.CreateBr(headB);
        b.SetInsertPoint(headB);
        ll::Value* i = b.CreateLoad(b.getInt64Ty(), idxAl);
        b.CreateCondBr(b.CreateICmpSLT(i, len), bodyB, endB);
        loops.push_back({endB, incB, cleanups.size()});
        b.SetInsertPoint(bodyB);
        scopes.emplace_back();
        if (!s.name2.empty()) scopes.back()[s.name2] = idxAl;
        ll::Value* ep = isStr ? b.CreateInBoundsGEP(b.getInt8Ty(), data, i)
                              : b.CreateInBoundsGEP(lt(itemTy), data, i);
        b.CreateStore(b.CreateLoad(lt(itemTy), ep), itemAl);
        scopes.back()[s.name] = itemAl;
        genStmts(s.body);
        scopes.pop_back();
        b.CreateBr(incB);
        b.SetInsertPoint(incB);
        b.CreateStore(b.CreateAdd(b.CreateLoad(b.getInt64Ty(), idxAl), b.getInt64(1)), idxAl);
        b.CreateBr(headB);
        loops.pop_back();
        b.SetInsertPoint(endB);
        break;
      }
      case Stmt::Repeat: {
        ll::Value* count = genExpr(*s.e1);
        trapUnless(b.CreateICmpSGE(count, b.getInt64(0)));
        auto* idxAl = entryAlloca(b.getInt64Ty(), "repeat.i");
        b.CreateStore(b.getInt64(0), idxAl);
        auto* headB = ll::BasicBlock::Create(ctx, "repeat.head", cur);
        auto* bodyB = ll::BasicBlock::Create(ctx, "repeat.body", cur);
        auto* incB = ll::BasicBlock::Create(ctx, "repeat.inc", cur);
        auto* endB = ll::BasicBlock::Create(ctx, "repeat.end", cur);
        b.CreateBr(headB);
        b.SetInsertPoint(headB);
        ll::Value* i = b.CreateLoad(b.getInt64Ty(), idxAl);
        b.CreateCondBr(b.CreateICmpSLT(i, count), bodyB, endB);
        loops.push_back({endB, incB, cleanups.size()});
        b.SetInsertPoint(bodyB);
        scopes.emplace_back();
        if (!s.name2.empty()) scopes.back()[s.name2] = idxAl;
        genStmts(s.body);
        scopes.pop_back();
        b.CreateBr(incB);
        b.SetInsertPoint(incB);
        b.CreateStore(b.CreateAdd(b.CreateLoad(b.getInt64Ty(), idxAl), b.getInt64(1)), idxAl);
        b.CreateBr(headB);
        loops.pop_back();
        b.SetInsertPoint(endB);
        break;
      }
      case Stmt::Until: {
        auto* headB = ll::BasicBlock::Create(ctx, "until.head", cur);
        auto* bodyB = ll::BasicBlock::Create(ctx, "until.body", cur);
        auto* endB = ll::BasicBlock::Create(ctx, "until.end", cur);
        b.CreateBr(headB);
        b.SetInsertPoint(headB);
        b.CreateCondBr(genExpr(*s.e1), endB, bodyB);
        loops.push_back({endB, headB, cleanups.size()});
        b.SetInsertPoint(bodyB);
        genBlock(s.body);
        b.CreateBr(headB);
        loops.pop_back();
        b.SetInsertPoint(endB);
        break;
      }
      case Stmt::Cycle: {
        auto* bodyB = ll::BasicBlock::Create(ctx, "cycle.body", cur);
        auto* endB = ll::BasicBlock::Create(ctx, "cycle.end", cur);
        b.CreateBr(bodyB);
        loops.push_back({endB, bodyB, cleanups.size()});
        b.SetInsertPoint(bodyB);
        genBlock(s.body);
        b.CreateBr(bodyB);
        loops.pop_back();
        b.SetInsertPoint(endB);
        break;
      }
      case Stmt::Assign: {
        bool sameVar = s.lhs->kind == Expr::Ident && s.e1->kind == Expr::Ident &&
                       s.lhs->sval == s.e1->sval;
        // The duty moves with make/transfer, or with an owned cargo source
        // (Sema records that in moveRoot; a seal source keeps its duty).
        bool rhsOwned = s.e1->kind == Expr::Make || s.e1->kind == Expr::Transfer ||
                        !s.e1->moveRoot.empty();
        bool lhsIsLocal = s.lhs->kind == Expr::Ident && isLocalSlot(s.lhs->sval);
        bool lhsIsGlobal = s.lhs->kind == Expr::Ident && !lhsIsLocal && gvars.count(s.lhs->sval) > 0;
        if (!sameVar && !s.e1->moveRoot.empty())
          markReleased(s.e1->moveRoot);  // assignment moves an owner out of the source
        ll::Value* addr = genAddr(*s.lhs);  // left side first (strict left-to-right)
        ll::Value* v = genExpr(*s.e1);
        if (lhsIsGlobal && (s.lhs->ty.k == Ty::Ptr || s.lhs->ty.k == Ty::Slice)) {
          // heap global: the old value is disposed of here, not at scope exit
          disposeGlobalOld(s.lhs->sval, s.lhs->ty, rhsOwned);
        } else if (s.lhs->kind == Expr::Ident) {
          if (hasCleanup(s.lhs->sval)) {
            if (!sameVar) {
              emitCleanupName(s.lhs->sval);
              if (rhsOwned) {
                if (s.e1->ty.k == Ty::Ptr || s.e1->ty.k == Ty::Slice)
                  registerCleanup(s.lhs->sval, addr, s.e1->ty);
                else if (s.e1->ty.k == Ty::Rec)
                  registerRecordCleanup(s.lhs->sval, addr, s.e1->ty.rec);
              }
            }
          } else if (rhsOwned && lhsIsLocal) {
            if (s.e1->ty.k == Ty::Ptr || s.e1->ty.k == Ty::Slice)
              registerCleanup(s.lhs->sval, addr, s.e1->ty);
            else if (s.e1->ty.k == Ty::Rec)
              registerRecordCleanup(s.lhs->sval, addr, s.e1->ty.rec);
          }
        }
        b.CreateStore(v, addr);
        break;
      }
      case Stmt::ExprS: genExpr(*s.e1); break;
    }
  }

  // ---- expressions ----
  static bool addressable(const Expr& e) {
    if (e.kind == Expr::Ident || e.kind == Expr::Index || e.kind == Expr::Deref) return true;
    return e.kind == Expr::Field && addressable(*e.args[0]);
  }

  ll::Value* genAddr(Expr& e) {
    switch (e.kind) {
      case Expr::Ident: return slot(e.sval);
      case Expr::Deref: return genExpr(*e.args[0]);  // the pointer value is the address
      case Expr::Index: {
        const Ty& bt = e.args[0]->ty;
        if (bt.k == Ty::Arr) {
          // the base is the array's own storage: take its address, bounds-check
          // against the compile-time count, then GEP into the array
          ll::Value* base = genAddr(*e.args[0]);
          ll::Value* idx = genExpr(*e.args[1]);
          if (checked) trapUnless(b.CreateICmpULT(idx, b.getInt64((uint64_t)bt.n)));
          return b.CreateInBoundsGEP(lt(bt), base, {b.getInt64(0), idx});
        }
        ll::Value* base = genExpr(*e.args[0]);
        ll::Value* idx = genExpr(*e.args[1]);
        if (bt.k == Ty::Slice) {
          ll::Value* p = b.CreateExtractValue(base, 0);
          if (checked) trapUnless(b.CreateICmpULT(idx, b.CreateExtractValue(base, 1)));
          return b.CreateInBoundsGEP(lt(bt.elem()), p, idx);
        }
        return b.CreateGEP(lt(bt.elem()), base, idx);
      }
      default: {  // Field
        const Ty& bt = e.args[0]->ty;
        ll::Value* base = genAddr(*e.args[0]);
        return b.CreateStructGEP(aggTy(bt), base, fieldIndex(bt, e.sval));
      }
    }
  }

  ll::Value* genExpr(Expr& e) {
    switch (e.kind) {
      case Expr::IntLit:
      case Expr::Int32Lit:
        // literals adapt: an integer literal typed float32 emits a float constant
        if (e.ty.isFloat()) return ll::ConstantFP::get(lt(e.ty), (double)e.ival);
        return ll::ConstantInt::get(lt(e.ty), (uint64_t)e.ival, true);
      case Expr::CharLit:
        return ll::ConstantInt::get(lt(e.ty), (uint64_t)e.ival, false);
      case Expr::FloatLit: return ll::ConstantFP::get(lt(e.ty), e.fval);
      case Expr::StrLit: {
        auto* gv = b.CreateGlobalString(e.sval, ".str", 0, mod.get());  // NUL-terminated
        std::vector<ll::Constant*> parts = {gv, ll::ConstantInt::get(b.getInt64Ty(), e.sval.size())};
        return ll::ConstantStruct::get(fat, parts);
      }
      case Expr::BoolLit: return b.getInt1(e.ival != 0);
      case Expr::NothingLit: return b.getInt8(0);
      case Expr::NowhereLit: return ll::ConstantPointerNull::get(b.getPtrTy());
      case Expr::Ident: return b.CreateLoad(lt(e.ty), slot(e.sval), e.sval);
      case Expr::Unary: {
        if (e.op == "addr") return genAddr(*e.args[0]);
        ll::Value* v = genExpr(*e.args[0]);
        if (e.op == "not") return b.CreateNot(v);
        if (e.op == "bnot") return b.CreateNot(v);  // integer bitwise NOT
        return e.ty.isFloat() ? b.CreateFNeg(v) : b.CreateNeg(v);  // wrapping
      }
      case Expr::Binary: return genBinary(e);
      case Expr::Index:
      case Expr::Deref: return b.CreateLoad(lt(e.ty), genAddr(e));
      case Expr::ArrayLit: {
        ll::Value* agg = ll::UndefValue::get(lt(e.ty));
        for (size_t i = 0; i < e.args.size(); ++i) {
          ll::Value* v = genExpr(*e.args[i]);
          agg = b.CreateInsertValue(agg, v, (unsigned)i);
        }
        return agg;
      }
      case Expr::Field: {
        if (addressable(e)) return b.CreateLoad(lt(e.ty), genAddr(e), e.sval);  // GEP + load
        ll::Value* v = genExpr(*e.args[0]);
        return b.CreateExtractValue(v, fieldIndex(e.args[0]->ty, e.sval));
      }
      case Expr::Call: return genCall(e);
      case Expr::Transfer: {
        if (!e.field.empty()) {
          // 'transfer m.f': the field's cleanup duty moves to the destination
          markReleased(e.sval + "." + e.field);
          ll::Value* base = slot(e.sval);
          ll::Value* fp = b.CreateStructGEP(recTy.at(e.target.rec), base, (unsigned)e.ival);
          return b.CreateLoad(lt(e.ty), fp);
        }
        markReleased(e.sval);
        return b.CreateLoad(lt(e.ty), slot(e.sval));
      }
      case Expr::Convert: return genConvert(e);
      case Expr::Make: return genMake(e);
      case Expr::Init: {
        bool isStr = e.sval == "str";
        ll::Type* at = isStr ? (ll::Type*)fat : (ll::Type*)recTy.at(e.sval);
        ll::Value* agg = ll::UndefValue::get(at);
        Ty base = e.ty;
        for (size_t i = 0; i < e.fields.size(); ++i) {  // source order, placed by declared index
          ll::Value* v = genExpr(*e.args[i]);
          agg = b.CreateInsertValue(agg, v, fieldIndex(base, e.fields[i]));
        }
        return agg;
      }
    }
    return nullptr;
  }

  ll::Value* genMake(Expr& e) {
    ll::Type* et = lt(e.target);
    uint64_t sz = mod->getDataLayout().getTypeAllocSize(et);
    bool arr = !e.args.empty();
    ll::Value* n = arr ? genExpr(*e.args[0]) : (ll::Value*)b.getInt64(1);
    if (arr) trapUnless(b.CreateICmpSGE(n, b.getInt64(0)));  // negative count traps
    ll::Value* p = b.CreateCall(rtCalloc(), {n, b.getInt64(sz)});
    ll::Value* isNull = b.CreateICmpEQ(p, ll::ConstantPointerNull::get(b.getPtrTy()));
    ll::Value* bad = arr ? b.CreateAnd(isNull, b.CreateICmpNE(n, b.getInt64(0))) : isNull;
    trapUnless(b.CreateNot(bad));  // allocation failure traps
    if (!arr) return p;
    ll::Value* agg = ll::UndefValue::get(fat);
    agg = b.CreateInsertValue(agg, p, 0);
    return b.CreateInsertValue(agg, n, 1);
  }

  ll::Value* genConvert(Expr& e) {
    ll::Value* v = genExpr(*e.args[0]);
    const Ty& from = e.args[0]->ty;
    const Ty& to = e.target;
    if (from.isInteger() && to.isInteger()) {
      unsigned fb = v->getType()->getIntegerBitWidth(), tb = lt(to)->getIntegerBitWidth();
      if (tb > fb) return from.isUnsigned() ? b.CreateZExt(v, lt(to)) : b.CreateSExt(v, lt(to));
      if (tb < fb) return b.CreateTrunc(v, lt(to));
      return v;  // same width: the bit pattern is reinterpreted
    }
    if (from.isInteger() && to.isFloat())
      return from.isUnsigned() ? b.CreateUIToFP(v, lt(to)) : b.CreateSIToFP(v, lt(to));
    if (from.isFloat() && to.isInteger()) {
      // saturating float -> int: NaN -> 0, clamps at both ends (llvm.fptoi.sat)
      return b.CreateIntrinsic(to.isUnsigned() ? ll::Intrinsic::fptoui_sat : ll::Intrinsic::fptosi_sat,
                               {lt(to), lt(from)}, {v});
    }
    if (from.isFloat() && to.isFloat()) {
      if (lt(to) == v->getType()) return v;
      return lt(to)->isFloatTy() ? b.CreateFPTrunc(v, lt(to)) : b.CreateFPExt(v, lt(to));
    }
    if (from.k == Ty::Ptr && to.k == Ty::Ptr) return v;
    if (from.k == Ty::Ptr && to.isInteger()) return b.CreatePtrToInt(v, lt(to));
    if (from.k == Ty::Ptr && to.k == Ty::Slice) {
      // ptr<array<T, N>> -> slice<T>: a borrowing view, no copy
      ll::Value* d = b.CreateInBoundsGEP(lt(from.elem().elem()), v, b.getInt64(0));
      ll::Value* agg = ll::UndefValue::get(fat);
      agg = b.CreateInsertValue(agg, d, 0);
      return b.CreateInsertValue(agg, b.getInt64((uint64_t)from.elem().n), 1);
    }
    return b.CreateIntToPtr(v, b.getPtrTy());  // int -> ptr
  }

  std::vector<ll::Value*> genCallArgs(Expr& e, FnInfo& fi) {
    std::vector<ll::Value*> args;
    for (size_t i = 0; i < fi.decl->params.size(); ++i) {
      if (i < e.args.size()) {
        if (fi.decl->params[i].transitMut && e.args[i]->kind == Expr::Ident) {
          args.push_back(slot(e.args[i]->sval));  // borrow by reference
        } else if (fi.decl->params[i].ty.k == Ty::Slice && e.args[i]->ty.k == Ty::Arr) {
          // array<T, N> decays to a borrowing { ptr, N } view at the call site
          ll::Value* p = genAddr(*e.args[i]);
          ll::Value* d = b.CreateInBoundsGEP(lt(e.args[i]->ty.elem()), p, b.getInt64(0));
          ll::Value* agg = ll::UndefValue::get(fat);
          agg = b.CreateInsertValue(agg, d, 0);
          args.push_back(b.CreateInsertValue(agg, b.getInt64((uint64_t)e.args[i]->ty.n), 1));
        } else {
          args.push_back(genExpr(*e.args[i]));
        }
      } else {  // default: evaluated at the call site, only globals visible
        auto saved = std::move(scopes);
        scopes.clear();
        args.push_back(genExpr(*fi.decl->params[i].def));
        scopes = std::move(saved);
      }
    }
    return args;
  }

  ll::Value* genCall(Expr& e) {
    FnInfo& fi = S.fns.at(e.sval);
    std::vector<ll::Value*> args = genCallArgs(e, fi);
    return b.CreateCall(callee.at(e.sval), args, fi.ret.k == Ty::Void ? "" : "call");
  }

  // 'dispatch ALL { ... }': evaluate every call's arguments in order, start each
  // call on its own thread, then join all of them at the closing brace.
  // (If a thread cannot be created, that call simply runs inline.)
  void genDispatchAll(Stmt& s) {
    usesThreads = true;
    auto* i64 = b.getInt64Ty();
    auto* ptrTy = b.getPtrTy();
    auto pcreate = mod->getOrInsertFunction(
        "pthread_create", ll::FunctionType::get(b.getInt32Ty(), {ptrTy, ptrTy, ptrTy, ptrTy}, false));
    auto pjoin = mod->getOrInsertFunction(
        "pthread_join", ll::FunctionType::get(b.getInt32Ty(), {i64, ptrTy}, false));
    auto* nullp = ll::ConstantPointerNull::get(ptrTy);
    struct Launch { ll::AllocaInst* tid; ll::AllocaInst* ok; };
    std::vector<Launch> ls;
    for (auto& m : s.body) {
      Expr& e = *m->e1;
      FnInfo& fi = S.fns.at(e.sval);
      std::vector<ll::Value*> args = genCallArgs(e, fi);
      std::vector<ll::Type*> fts;
      for (auto* a : args) fts.push_back(a->getType());
      if (fts.empty()) fts.push_back(b.getInt8Ty());
      auto* st = ll::StructType::get(ctx, fts);
      auto* blk = entryAlloca(st, "dsp.args");
      for (size_t i = 0; i < args.size(); ++i) b.CreateStore(args[i], b.CreateStructGEP(st, blk, i));

      auto* thunk = ll::Function::Create(ll::FunctionType::get(ptrTy, {ptrTy}, false),
                                         ll::Function::InternalLinkage,
                                         "truck.thunk." + std::to_string(thunkCount++), *mod);
      thunk->addFnAttr(ll::Attribute::NoUnwind);
      {
        ll::IRBuilder<> tb(ctx);
        tb.SetInsertPoint(ll::BasicBlock::Create(ctx, "entry", thunk));
        std::vector<ll::Value*> cargs;
        for (size_t i = 0; i < args.size(); ++i)
          cargs.push_back(tb.CreateLoad(fts[i], tb.CreateStructGEP(st, thunk->getArg(0), i)));
        tb.CreateCall(callee.at(e.sval), cargs);
        tb.CreateRet(nullp);
      }

      auto* tid = entryAlloca(i64, "dsp.tid");
      auto* ok = entryAlloca(b.getInt1Ty(), "dsp.ok");
      b.CreateStore(b.getInt64(0), tid);
      ll::Value* rc = b.CreateCall(pcreate, {tid, nullp, thunk, blk});
      ll::Value* started = b.CreateICmpEQ(rc, b.getInt32(0));
      b.CreateStore(started, ok);
      auto* inlineB = ll::BasicBlock::Create(ctx, "dsp.inline", cur);
      auto* contB = ll::BasicBlock::Create(ctx, "dsp.cont", cur);
      b.CreateCondBr(started, contB, inlineB);
      b.SetInsertPoint(inlineB);
      b.CreateCall(thunk, {blk});
      b.CreateBr(contB);
      b.SetInsertPoint(contB);
      ls.push_back({tid, ok});
    }
    for (auto& l : ls) {
      auto* joinB = ll::BasicBlock::Create(ctx, "dsp.join", cur);
      auto* nextB = ll::BasicBlock::Create(ctx, "dsp.next", cur);
      b.CreateCondBr(b.CreateLoad(b.getInt1Ty(), l.ok), joinB, nextB);
      b.SetInsertPoint(joinB);
      b.CreateCall(pjoin, {b.CreateLoad(i64, l.tid), nullp});
      b.CreateBr(nextB);
      b.SetInsertPoint(nextB);
    }
  }

  ll::Value* genLogic(Expr& e, bool isAnd) {
    ll::Value* l = genExpr(*e.args[0]);
    auto* lhsEnd = b.GetInsertBlock();
    auto* rhsB = ll::BasicBlock::Create(ctx, isAnd ? "and.rhs" : "or.rhs", cur);
    auto* endB = ll::BasicBlock::Create(ctx, isAnd ? "and.end" : "or.end", cur);
    if (isAnd) b.CreateCondBr(l, rhsB, endB);
    else b.CreateCondBr(l, endB, rhsB);
    b.SetInsertPoint(rhsB);
    ll::Value* r = genExpr(*e.args[1]);
    auto* rhsEnd = b.GetInsertBlock();
    b.CreateBr(endB);
    b.SetInsertPoint(endB);
    auto* phi = b.CreatePHI(b.getInt1Ty(), 2);
    phi->addIncoming(b.getInt1(!isAnd), lhsEnd);
    phi->addIncoming(r, rhsEnd);
    return phi;
  }

  ll::Value* genBinary(Expr& e) {
    const std::string& op = e.op;
    if (op == "and" || op == "or") return genLogic(e, op == "and");
    ll::Value* l = genExpr(*e.args[0]);
    ll::Value* r = genExpr(*e.args[1]);
    Ty t = e.args[0]->ty;
    bool f = t.isFloat(), u = t.isUnsigned();
    // integer arithmetic wraps (two's complement) — overflow is defined
    if (op == "+") return f ? b.CreateFAdd(l, r) : b.CreateAdd(l, r);
    if (op == "-") return f ? b.CreateFSub(l, r) : b.CreateSub(l, r);
    if (op == "*") return f ? b.CreateFMul(l, r) : b.CreateMul(l, r);
    if (op == "/" || op == "%") {
      if (!f)  // integer division/remainder by zero traps (was undefined)
        trapUnless(b.CreateICmpNE(r, ll::ConstantInt::get(r->getType(), 0)));
      if (op == "/") return f ? b.CreateFDiv(l, r) : u ? b.CreateUDiv(l, r) : b.CreateSDiv(l, r);
      return f ? b.CreateFRem(l, r) : u ? b.CreateURem(l, r) : b.CreateSRem(l, r);
    }
    if (op == "band") return b.CreateAnd(l, r);
    if (op == "bor") return b.CreateOr(l, r);
    if (op == "bxor") return b.CreateXor(l, r);
    if (op == "shl" || op == "shr") {
      // a negative or too-large shift count traps (the unsigned compare
      // catches both: a negative count wraps to a huge unsigned value)
      trapUnless(b.CreateICmpULE(r, ll::ConstantInt::get(r->getType(), t.width() - 1)));
      if (op == "shl") return b.CreateShl(l, r);
      return u ? b.CreateLShr(l, r) : b.CreateAShr(l, r);
    }
    if (t.k == Ty::Str) {  // == / != compare content
      ll::Value* c = b.CreateCall(getStrEq(), {l, r});
      return op == "==" ? c : b.CreateNot(c);
    }
    if (op == "==") return f ? b.CreateFCmpOEQ(l, r) : b.CreateICmpEQ(l, r);
    if (op == "!=") return f ? b.CreateFCmpUNE(l, r) : b.CreateICmpNE(l, r);
    if (op == "<") return f ? b.CreateFCmpOLT(l, r) : u ? b.CreateICmpULT(l, r) : b.CreateICmpSLT(l, r);
    if (op == ">") return f ? b.CreateFCmpOGT(l, r) : u ? b.CreateICmpUGT(l, r) : b.CreateICmpSGT(l, r);
    if (op == "<=") return f ? b.CreateFCmpOLE(l, r) : u ? b.CreateICmpULE(l, r) : b.CreateICmpSLE(l, r);
    return f ? b.CreateFCmpOGE(l, r) : u ? b.CreateICmpUGE(l, r) : b.CreateICmpSGE(l, r);  // >=
  }
};

// ============================================================================
// AST dump — canonical text form, shared with self/boxes.truck for cross-checking
// ============================================================================

// --dump-typed appends " :<type>" to every expression node in the AST dump
static bool g_typedDump = false;

static std::string astEsc(const std::string& s) {
  std::string o;
  for (unsigned char c : s) {
    if (c == '"') o += "\\\"";
    else if (c == '\\') o += "\\\\";
    else if (c == '\n') o += "\\n";
    else if (c == '\t') o += "\\t";
    else if (c < 32 || c >= 127) {
      static const char* hx = "0123456789abcdef";
      o += "\\x";
      o += hx[c >> 4];
      o += hx[c & 15];
    } else o += (char)c;
  }
  return o;
}
static void astHead(std::string& o, const char* h, Pos p) {
  o += "(";
  o += h;
  o += "@" + std::to_string(p.line) + ":" + std::to_string(p.col);
}
static void astType(const TypeRef& t, std::string& o) {
  if (t.transitMut) o += "transit_mut ";
  else if (t.transit) o += "transit ";
  o += t.name;
  if (!t.args.empty()) {
    o += "<";
    for (auto& a : t.args) astType(a, o);
    if (t.name == "array") o += ", " + std::to_string(t.n);
    o += ">";
  }
}
static void astExpr(const Expr& e, std::string& o) {
  auto kid = [&](const Expr& k) { o += " "; astExpr(k, o); };
  switch (e.kind) {
    case Expr::IntLit: astHead(o, "int", e.pos); o += " " + std::to_string(e.ival); break;
    case Expr::Int32Lit: astHead(o, "i32", e.pos); o += " " + std::to_string(e.ival); break;
    case Expr::CharLit: astHead(o, "char", e.pos); o += " " + std::to_string(e.ival); break;
    case Expr::FloatLit: astHead(o, "float", e.pos); o += " " + e.sval; break;
    case Expr::StrLit: astHead(o, "str", e.pos); o += " \"" + astEsc(e.sval) + "\""; break;
    case Expr::BoolLit: astHead(o, "bool", e.pos); o += e.ival ? " true" : " false"; break;
    case Expr::NothingLit: astHead(o, "nothing", e.pos); break;
    case Expr::NowhereLit: astHead(o, "nowhere", e.pos); break;
    case Expr::Ident: astHead(o, "id", e.pos); o += " " + e.sval; break;
    case Expr::Unary: astHead(o, "un", e.pos); o += " " + e.op; kid(*e.args[0]); break;
    case Expr::Binary: astHead(o, "bin", e.pos); o += " " + e.op; kid(*e.args[0]); kid(*e.args[1]); break;
    case Expr::Field: astHead(o, "fld", e.pos); kid(*e.args[0]); o += " " + e.sval; break;
    case Expr::Index: astHead(o, "idx", e.pos); kid(*e.args[0]); kid(*e.args[1]); break;
    case Expr::Deref: astHead(o, "deref", e.pos); kid(*e.args[0]); break;
    case Expr::Call:
      astHead(o, "call", e.pos);
      o += " " + e.sval;
      for (auto& a : e.args) kid(*a);
      break;
    case Expr::Init:
      astHead(o, "init", e.pos);
      o += " " + e.sval;
      for (size_t i = 0; i < e.fields.size(); ++i) {
        o += " (" + e.fields[i];
        kid(*e.args[i]);
        o += ")";
      }
      break;
    case Expr::Convert:
      astHead(o, "conv", e.pos);
      o += " ";
      astType(e.tr, o);
      kid(*e.args[0]);
      break;
    case Expr::Make:
      astHead(o, "make", e.pos);
      o += " ";
      astType(e.tr, o);
      if (!e.args.empty()) kid(*e.args[0]);
      break;
    case Expr::Transfer:
      astHead(o, "transfer", e.pos);
      o += " " + e.sval;
      if (!e.field.empty()) o += "." + e.field;
      break;
    case Expr::ArrayLit:
      astHead(o, "arrlit", e.pos);
      for (auto& a : e.args) kid(*a);
      break;
  }
  if (g_typedDump) {
    o += " :";
    o += e.ty.str();
  }
  o += ")";
}
static const char* astPolicy(int p) { return p == 0 ? "ALL" : p == 1 ? "ANY" : "NONE"; }
static void astReq(const CheckReq& r, std::string& o) {
  o += "(";
  if (r.isGroup) {
    o += "group ";
    o += r.name;
    o += " ";
    o += astPolicy(r.policy);
    for (auto& q : r.group) {
      o += " ";
      astReq(q, o);
    }
  } else {
    o += "req \"";
    o += astEsc(r.name);
    o += "\" ";
    astExpr(*r.expr, o);
  }
  o += ")";
}
static void astStmt(const Stmt& s, std::string& o);
static void astBlock(const char* name, const std::vector<StmtP>& v, std::string& o) {
  o += "(";
  o += name;
  for (auto& s : v) {
    o += " ";
    astStmt(*s, o);
  }
  o += ")";
}
static void astStmt(const Stmt& s, std::string& o) {
  switch (s.kind) {
    case Stmt::Bind:
      astHead(o, s.isSeal ? "seal" : "cargo", s.pos);
      o += " " + s.name + " ";
      astType(s.tr, o);
      o += " ";
      astExpr(*s.e1, o);
      break;
    case Stmt::Deliver:
      astHead(o, "deliver", s.pos);
      if (s.e1) {
        o += " ";
        astExpr(*s.e1, o);
      }
      break;
    case Stmt::Drop: astHead(o, "drop", s.pos); o += " "; astExpr(*s.e1, o); break;
    case Stmt::If:
      astHead(o, "if", s.pos);
      o += " ";
      astExpr(*s.e1, o);
      o += " ";
      astBlock("then", s.body, o);
      if (s.hasElse) {
        o += " ";
        astBlock("else", s.elseBody, o);
      }
      break;
    case Stmt::Loop:
      astHead(o, "loop", s.pos);
      if (s.e1) {
        o += " ";
        astExpr(*s.e1, o);
      }
      o += " ";
      astBlock("body", s.body, o);
      break;
    case Stmt::Break: astHead(o, "break", s.pos); break;
    case Stmt::Continue: astHead(o, "continue", s.pos); break;
    case Stmt::Assign:
      astHead(o, "set", s.pos);
      o += " ";
      astExpr(*s.lhs, o);
      o += " ";
      astExpr(*s.e1, o);
      break;
    case Stmt::ExprS: astHead(o, "expr", s.pos); o += " "; astExpr(*s.e1, o); break;
    case Stmt::Check:
      astHead(o, "check", s.pos);
      o += " ";
      o += astPolicy(s.policy);
      for (auto& r : s.reqs) {
        o += " ";
        astReq(r, o);
      }
      if (s.hasPassed) {
        o += " ";
        astBlock("passed", s.body, o);
      }
      if (s.hasElse) {
        o += " ";
        astBlock("failed", s.elseBody, o);
      }
      break;
    case Stmt::Route:
      astHead(o, "route", s.pos);
      o += " ";
      if (!s.name2.empty()) o += s.name2 + " ";
      o += s.name + " ";
      astExpr(*s.e1, o);
      o += " ";
      astBlock("body", s.body, o);
      break;
    case Stmt::Repeat:
      astHead(o, "repeat", s.pos);
      o += " ";
      astExpr(*s.e1, o);
      if (!s.name2.empty()) o += " " + s.name2;
      o += " ";
      astBlock("body", s.body, o);
      break;
    case Stmt::Until:
      astHead(o, "until", s.pos);
      o += " ";
      astExpr(*s.e1, o);
      o += " ";
      astBlock("body", s.body, o);
      break;
    case Stmt::Cycle:
      astHead(o, "cycle", s.pos);
      o += " ";
      astBlock("body", s.body, o);
      break;
    case Stmt::Skip: astHead(o, "skip", s.pos); break;
    case Stmt::Abort: astHead(o, "abort", s.pos); break;
    case Stmt::Handoff: astHead(o, "handoff", s.pos); break;
    case Stmt::Release:
      astHead(o, "release", s.pos);
      o += " ";
      astExpr(*s.e1, o);
      break;
    case Stmt::Warehouse:
      astHead(o, "warehouse", s.pos);
      o += " " + s.name + " ";
      astBlock("body", s.body, o);
      break;
    case Stmt::Group:
      astHead(o, "dispatch-group", s.pos);
      o += s.policy ? " ALL " : " SEQ ";
      astBlock("body", s.body, o);
      break;
    case Stmt::Manifest:
      astHead(o, "manifest", s.pos);
      o += " " + s.name + " ";
      astBlock("body", s.body, o);
      break;
  }
  o += ")";
}
static std::string astProgram(const Program& P) {
  std::string o;
  for (auto& r : P.recs) {
    astHead(o, "record", r.pos);
    o += " " + r.name;
    for (auto& [n, t] : r.fields) {
      o += " (" + n + " ";
      astType(t, o);
      o += ")";
    }
    o += ")\n";
  }
  for (auto& f : P.fns) {
    astHead(o, f.isExtern ? "extern" : "ship", f.pos);
    o += " " + f.name + " (params";
    for (auto& pr : f.params) {
      o += pr.want ? " (want " : " (need ";
      o += pr.name + " ";
      astType(pr.tr, o);
      if (pr.want) {
        o += " ";
        astExpr(*pr.def, o);
      }
      o += ")";
    }
    o += ") ";
    astType(f.ret, o);
    if (!f.isExtern) {
      o += " ";
      astBlock("body", f.body, o);
    }
    o += ")\n";
  }
  for (auto& g : P.globals) {
    astStmt(*g, o);
    o += "\n";
  }
  return o;
}

// ============================================================================
// Driver — optimize, emit, link
// ============================================================================

// ---- diagnostics rendering (v1.6) ------------------------------------------
//
// Human output becomes rustc-style: "error[code]: message", a source snippet
// with the caret under the offending token, did-you-mean help for unknown
// names/functions/fields, and an "aborting due to N previous errors" tail.
// Colors on stderr only when it is a terminal (NO_COLOR / CLICOLOR_FORCE /
// TERM=dumb respected; --color / --no-color override). The machine-readable
// --dump-diags format below is unchanged.

static bool g_color = false;

static std::string red(const std::string& s) { return g_color ? "\x1b[1;31m" + s + "\x1b[0m" : s; }
static std::string blue(const std::string& s) { return g_color ? "\x1b[1;34m" + s + "\x1b[0m" : s; }
static std::string cyan(const std::string& s) { return g_color ? "\x1b[1;36m" + s + "\x1b[0m" : s; }
static std::string bold(const std::string& s) { return g_color ? "\x1b[1m" + s + "\x1b[0m" : s; }

static size_t digitsOf(size_t n) {
  size_t d = 1;
  while (n >= 10) {
    n /= 10;
    d++;
  }
  return d;
}

// Levenshtein distance with two rolling rows (candidate sets are small).
static size_t lev(const std::string& a, const std::string& b) {
  if (a == b) return 0;
  if (a.empty()) return b.size();
  if (b.empty()) return a.size();
  std::vector<size_t> prev(b.size() + 1, 0), cur(b.size() + 1, 0);
  for (size_t j = 0; j <= b.size(); ++j) prev[j] = j;
  for (size_t i = 1; i <= a.size(); ++i) {
    cur[0] = i;
    for (size_t j = 1; j <= b.size(); ++j) {
      size_t sub = prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
      size_t ins = cur[j - 1] + 1;
      size_t del = prev[j] + 1;
      size_t m = sub < ins ? sub : ins;
      cur[j] = m < del ? m : del;
    }
    std::swap(prev, cur);
  }
  return prev[b.size()];
}

// Closest candidate: distance <= 2 for names of 4+ chars, else <= 1; ties go
// to the lexicographically smallest name, independent of iteration order.
static std::string closestName(const std::string& bad, const std::set<std::string>& cands) {
  std::string best;
  size_t bestD = (size_t)-1;
  for (const std::string& c : cands) {
    size_t m = bad.size() < c.size() ? bad.size() : c.size();
    size_t limit = m >= 4 ? 2 : 1;
    size_t d = lev(bad, c);
    if (d == 0 || d > limit) continue;
    if (d < bestD || (d == bestD && (best.empty() || c < best))) {
      bestD = d;
      best = c;
    }
  }
  return best;
}

// The `which`-th (0-based) '...' quoted segment of a message, or "".
static std::string quotedName(const std::string& msg, size_t which) {
  size_t pos = 0;
  for (size_t k = 0; k <= which; ++k) {
    size_t a = msg.find('\'', pos);
    if (a == std::string::npos) return "";
    size_t b = msg.find('\'', a + 1);
    if (b == std::string::npos) return "";
    if (k == which) return msg.substr(a + 1, b - a - 1);
    pos = b + 1;
  }
  return "";
}

static std::vector<std::string> srcLines(const std::string& src) {
  std::vector<std::string> lines;
  size_t start = 0;
  for (size_t i = 0; i < src.size(); ++i) {
    if (src[i] == '\n') {
      lines.push_back(src.substr(start, i - start));
      start = i + 1;
    }
  }
  if (start < src.size()) lines.push_back(src.substr(start));
  return lines;
}

static std::string expandTabs(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 16);
  for (char c : s) out += (c == '\t') ? "    " : std::string(1, c);
  return out;
}

// Visual (tab-expanded) width of the first byteCol-1 bytes of `line`.
static size_t visualWidth(const std::string& line, size_t byteCol) {
  size_t w = 0;
  for (size_t i = 0; i + 1 < byteCol && i < line.size(); ++i) w += line[i] == '\t' ? 4 : 1;
  return w;
}

// Length of the identifier token starting at byte index `idx` (1 caret when
// the error does not point at an identifier).
static size_t tokenLenAt(const std::string& line, size_t idx) {
  if (idx >= line.size()) return 1;
  unsigned char c = (unsigned char)line[idx];
  if (!std::isalnum(c) && c != '_') return 1;
  size_t n = 0;
  while (idx + n < line.size()) {
    unsigned char d = (unsigned char)line[idx + n];
    if (!std::isalnum(d) && d != '_') break;
    n++;
  }
  return n;
}

struct RenderCtx {
  const std::vector<std::string>* files;
  const std::vector<std::string>* srcs;
  const Sema* sema;  // nullptr while only syntax errors exist
};

// did-you-mean / field-list help lines for the errors where they pay off.
static void diagHelps(const RenderCtx& cx, const Diag& d, std::vector<std::string>& helps) {
  if (!cx.sema) return;
  if (d.code == "E017" || d.code == "E018") {
    std::string bad = quotedName(d.msg, 0);
    if (bad.empty()) return;
    std::set<std::string> cands;
    if (d.code == "E018") {
      for (const auto& [n, fi] : cx.sema->fns) cands.insert(n);
    } else {
      for (const auto& [n, vi] : cx.sema->globals) cands.insert(n);
      for (const auto& [n, fi] : cx.sema->fns) cands.insert(n);
      for (const auto& [n, ri] : cx.sema->recs) cands.insert(n);
    }
    std::string hit = closestName(bad, cands);
    if (!hit.empty()) helps.push_back("did you mean '" + hit + "'?");
    return;
  }
  if (d.code == "E008" || d.code == "E014") {
    std::string rec = quotedName(d.msg, 0);
    auto it = cx.sema->recs.find(rec);
    if (it == cx.sema->recs.end()) return;
    std::string list;
    for (const auto& [fn, ft] : it->second.fields) {
      if (!list.empty()) list += ", ";
      list += fn;
    }
    if (list.empty()) return;
    helps.push_back("'" + rec + "' has fields: " + list);
    return;
  }
}

// one "-->" span with a source window and a caret; used for errors and notes
static void renderSpan(const RenderCtx& cx, Pos pos, std::ostream& os) {
  std::string fname =
      pos.file >= 0 && pos.file < (int)cx.files->size() ? (*cx.files)[pos.file] : "<input>";
  bool haveSrc = cx.srcs && pos.file >= 0 && pos.file < (int)cx.srcs->size();
  size_t lineNo = (size_t)(pos.line < 1 ? 1 : pos.line);
  size_t lo = lineNo >= 2 ? lineNo - 1 : 1;
  size_t hi = lineNo + 1;
  std::vector<std::string> lines;
  if (haveSrc) {
    lines = srcLines((*cx.srcs)[pos.file]);
    if (lines.empty() && lineNo == 1) lines.push_back("");
    size_t last = lines.size();
    if (hi > last) hi = last;
    if (lo > last) lo = last;
    if (hi < lineNo) hi = lineNo;  // EOF errors: no context, but keep the gutter
  }
  size_t W = digitsOf(hi > lineNo ? hi : lineNo);
  std::string pad(W, ' ');
  os << pad << blue("-->") << " " << fname << ":" << pos.line << ":" << pos.col << "\n";
  os << pad << blue(" |") << "\n";
  if (haveSrc && lineNo >= lo && lineNo <= hi && lineNo <= lines.size()) {
    for (size_t n = lo; n <= hi && n <= lines.size(); ++n) {
      os << blue(std::string(W - digitsOf(n), ' ') + std::to_string(n)) << blue(" | ")
         << expandTabs(lines[n - 1]) << "\n";
      if (n == lineNo) {
        std::string raw = lines[n - 1];
        size_t col = pos.col < 1 ? 1 : (size_t)pos.col;
        size_t vis = visualWidth(raw, col);
        size_t len = tokenLenAt(raw, col - 1);
        os << pad << blue(" | ") << std::string(vis, ' ') << red(std::string(len, '^')) << "\n";
      }
    }
  }
  os << pad << blue(" |") << "\n";
}

static void renderDiag(const RenderCtx& cx, const Diag& d, std::ostream& os) {
  os << red("error[" + d.code + "]") << ": " << bold(d.msg) << "\n";
  renderSpan(cx, d.pos, os);
  std::vector<std::string> helps;
  diagHelps(cx, d, helps);
  for (const std::string& h : helps) os << cyan("help:") << " " << h << "\n";
  if (!d.help.empty()) os << cyan("help:") << " " << d.help << "\n";
  if (d.hasNote) {
    os << blue("note") << ": " << d.note << "\n";
    renderSpan(cx, d.notePos, os);
  }
}

static void renderAll(const RenderCtx& cx, const std::vector<Diag>& diags, std::ostream& os) {
  for (size_t i = 0; i < diags.size(); ++i) {
    renderDiag(cx, diags[i], os);
    if (i + 1 < diags.size()) os << "\n";
  }
  if (!diags.empty()) {
    os << red("error") << ": aborting due to " << diags.size()
        << (diags.size() == 1 ? " previous error" : " previous errors") << "\n";
  }
}

// machine-readable form used by --dump-diags / --dump-typed: "file:line:col code message"
static void printDumpDiag(const std::vector<std::string>& files, const Diag& d) {
  std::string f = d.pos.file >= 0 && d.pos.file < (int)files.size() ? files[d.pos.file] : "<input>";
  std::cout << f << ":" << d.pos.line << ":" << d.pos.col << " " << d.code << " " << d.msg << "\n";
}

static void sortDiags(std::vector<Diag>& v) {
  std::stable_sort(v.begin(), v.end(), [](const Diag& a, const Diag& b) {
    if (a.pos.file != b.pos.file) return a.pos.file < b.pos.file;
    return a.pos.line != b.pos.line ? a.pos.line < b.pos.line : a.pos.col < b.pos.col;
  });
}

// Shared tail of --dump-diags / --dump-typed: load, check, print sorted diagnostics;
// with no diagnostics, --dump-typed also prints the AST dump with expression types.
static int dumpDiagsOrTyped(const std::string& in, const std::vector<std::string>& incDirs, bool typed) {
  Loader loader;
  loader.incDirs = incDirs;
  Program prog;
  try {
    prog = loader.loadAll(in);
  } catch (CompileError& e) {
    printDumpDiag(loader.files, e.d);
    return 1;
  }
  for (auto& d : loader.parseDiags) {
    printDumpDiag(loader.files, d);
  }
  if (!loader.parseDiags.empty()) return 1;
  Sema sema;
  sema.run(prog);
  sortDiags(sema.diags);
  for (auto& d : sema.diags) printDumpDiag(loader.files, d);
  if (!sema.diags.empty()) return 1;
  if (typed) {
    g_typedDump = true;
    std::cout << astProgram(prog);
  }
  return 0;
}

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

  {"E001",
   "unknown type",
   "A type name the compiler does not know was used in a binding, parameter or\n"
   "record field. Types are lowercase for primitives (int, int32, byte, float,\n"
   "str, bool, void) and 'ptr<T>' / 'slice<T>' build them up; records must be\n"
   "declared (or imported) before use.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo xs: slice<int> = make int[4]   -- ok\n"
   "    cargo ys: slice<in>   = make int[4]  -- E001: 'in' is a typo"
  },
  {"E002",
   "binding is missing 'cargo' or 'seal'",
   "Every local binding must say how it relates to its value: 'cargo' for a\n"
   "mutable binding (and the owner of made/moved heap resources), 'seal' for a\n"
   "permanent, immutable one.\n"
   "\n"
   "Example:\n"
   "\n"
   "    x: int = 5          -- E002\n"
   "    cargo x: int = 5    -- mutable\n"
   "    seal y: int = 5     -- immutable"
  },
  {"E003",
   "parameter is missing 'need' or 'want'",
   "Function parameters must be marked 'need' (required argument) or 'want'\n"
   "(optional argument with a default).\n"
   "\n"
   "Example:\n"
   "\n"
   "    ship add(need a: int, want b: int = 1) -> int {\n"
   "      deliver a + b\n"
   "    }"
  },
  {"E004",
   "type mismatch (expected X, found Y)",
   "The types of an expression and its context do not agree. Read the pair in\n"
   "the message: the first type is what the position needs, the second is what\n"
   "the expression produces. Records must match exactly, numbers do not\n"
   "implicitly mix int/int32/float.\n"
   "\n"
   "Fixes: make the expression produce the wanted type, or convert explicitly\n"
   "('convert int(...)', 'convert float(...)', 'convert int32(...)')."
  },
  {"E005",
   "cannot reassign an immutable binding (seal or parameter)",
   "The binding was declared with 'seal' (or is a parameter) and 'seal'\n"
   "bindings can never be reassigned. Mutate it with a 'cargo' declaration\n"
   "instead, or copy it into a new 'cargo' local.\n"
   "\n"
   "Example:\n"
   "\n"
   "    seal n: int = 0\n"
   "    n = n + 1          -- E005\n"
   "    cargo m: int = 0\n"
   "    m = m + 1          -- ok"
  },
  {"E006",
   "call without 'dispatch'",
   "Logistics marks calls explicitly so effectful statements stand out. A call\n"
   "statement must start with 'dispatch'; bare names are reads of variables.\n"
   "\n"
   "Example:\n"
   "\n"
   "    report(\"hi\")          -- E006\n"
   "    dispatch report(\"hi\") -- ok\n"
   "    seal n: int = dispatch len(s)   -- ok inside an expression"
  },
  {"E007",
   "field access on a non-record type",
   "Only records have named fields. The expression before '.' is not a record:\n"
   "check what the expression actually returns (a slice, a ptr, a str?). Slices\n"
   "expose .data / .len only when a std helper defines them as records."
  },
  {"E008",
   "record has no such field",
   "The record type exists, but has no field with this name. The 'help:' line\n"
   "lists the fields the record actually has. Field names are exact, so check\n"
   "spelling and case.\n"
   "\n"
   "Example:\n"
   "\n"
   "    manifest delivery { cargo product: int = 0 }\n"
   "    dispatch report(delivery.prod)   -- E008: 'product' exists"
  },
  {"E009",
   "wrong number of arguments",
   "The call passes a different number of arguments than the ship declares.\n"
   "The message shows the accepted range: 'N' when all arguments are 'need',\n"
   "'N..M' when some are optional 'want' parameters with defaults.\n"
   "\n"
   "Example:\n"
   "\n"
   "    ship add(need a: int, need b: int) -> int {\n"
   "      deliver a + b\n"
   "    }\n"
   "    dispatch add(1)      -- E009: 'add' takes 2 argument(s), got 1"
  },
  {"E010",
   "'deliver' does not match the return type",
   "The value delivered does not match what the ship promises with '->', or a\n"
   "'void' ship delivered a value, or a value-returning ship used a bare\n"
   "'deliver'. Every path through the body must deliver the promised type.\n"
   "\n"
   "Example:\n"
   "\n"
   "    ship one() -> int {\n"
   "      deliver \"1\"   -- E010: expected int, found str\n"
   "    }"
  },
  {"E011",
   "'break'/'continue' outside of a loop",
   "The classic 'break' and 'continue' only work inside 'loop'. Logistics-style\n"
   "code loops with 'until' / 'cycle' / 'route' / 'repeat', and its control\n"
   "words are 'abort' (leave the loop) and 'skip'/'handoff' (next iteration).\n"
   "\n"
   "Example:\n"
   "\n"
   "    cycle { abort }          -- ok\n"
   "    until done { continue }  -- E011: use 'skip' or 'handoff'"
  },
  {"E012",
   "condition must be bool",
   "Conditions are strictly bool: 'if' and 'loop' conditions take no int, no\n"
   "pointer and no 'maybe' value. Compare explicitly instead of relying on\n"
   "truthiness.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo n: int = 1\n"
   "    if n { ... }        -- E012\n"
   "    if n != 0 { ... }   -- ok"
  },
  {"E013",
   "record literal is missing field(s)",
   "A record literal must set every field of the record exactly once. The\n"
   "message names the missing field(s); set them in any order.\n"
   "\n"
   "Example:\n"
   "\n"
   "    record pair { a: int, b: int }\n"
   "    seal p: pair = pair { a = 1 }        -- E013: 'b' is missing\n"
   "    seal q: pair = pair { a = 1, b = 2 } -- ok"
  },
  {"E014",
   "wrong type for a field in a record literal",
   "One field of a record literal got a value of a different type than the\n"
   "record declares. The message names the record and the field; convert or\n"
   "fix the value.\n"
   "\n"
   "Example:\n"
   "\n"
   "    record pair { a: int, b: int }\n"
   "    seal p: pair = pair { a = 1, b = \"x\" }  -- E014: b wants int"
  },
  {"E015",
   "name is already declared in an enclosing scope",
   "Logistics has no shadowing: a name may be declared only once per scope.\n"
   "Reuse the existing binding directly or pick a new name; after the first\n"
   "declaration it stays in force for the whole scope.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo i: int = 0\n"
   "    cargo i: int = 1   -- E015"
  },
  {"E016",
   "'nothing' used in arithmetic or comparison",
   "A call of a 'void' ship (or another 'nothing' value) was used where a value\n"
   "is needed. Dispatch the call as a statement instead, or use a ship that\n"
   "returns something.\n"
   "\n"
   "Example:\n"
   "\n"
   "    dispatch log(\"x\")                 -- void call as a statement: ok\n"
   "    cargo n: int = dispatch log(\"x\")  -- E016: log returns nothing"
  },
  {"E017",
   "unknown name",
   "No binding, global or record with this name is in scope at this point.\n"
   "Check the spelling and the import list (names from another file must be\n"
   "imported). The 'did you mean' hint suggests the closest known name.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo vlaue: int = 1\n"
   "    dispatch report(value)   -- E017: did you mean 'vlaue'?"
  },
  {"E018",
   "unknown function",
   "No ship (function) with this name is declared or imported. Check the\n"
   "spelling; if it lives in a std module, import that module first. The 'did\n"
   "you mean' hint suggests the closest known function.\n"
   "\n"
   "Example:\n"
   "\n"
   "    import \"std/io.truck\"\n"
   "    dispatch prnt(\"hi\")   -- E018: did you mean 'print_int'?"
  },
  {"E019",
   "name is declared twice",
   "Two globals, two functions, two manifests or two record fields share one\n"
   "name at the same level. Rename one of them.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo total: int = 0\n"
   "    cargo total: int = 1   -- E019: 'total' is declared twice"
  },
  {"E021",
   "invalid 'convert'",
   "The 'convert T(...)' form exists only for the pairs the language defines\n"
   "(int<->float, int<->int32, int<->byte and the str helpers in std/str).\n"
   "Anything else needs an explicit conversion ship.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo f: float = convert float(3)      -- ok\n"
   "    cargo b: bool = convert bool(1)        -- E021"
  },
  {"E022",
   "not a place (cannot take its address or borrow it)",
   "'addr x', writes through '^' and 'transit_mut' borrows need a place: a\n"
   "variable, a field, an index or a deref, something with storage. Arbitrary\n"
   "expression results have no storage to point at.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo n: int = 3\n"
   "    dispatch setv(addr (n + 1), 5)   -- E022: 'n + 1' is not a place\n"
   "    dispatch setv(addr n, 5)         -- ok"
  },
  {"E023",
   "index or deref type error",
   "'^' needs a 'ptr<T>', indexing needs a 'slice<T>' (or str) and the index\n"
   "must be an int. The message says which of the three failed and what type\n"
   "appeared instead.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo xs: slice<int> = make int[4]\n"
   "    seal n: int = xs^           -- E023: '^' needs a ptr\n"
   "    seal n: int = xs[0]         -- ok"
  },
  {"E024",
   "'drop' needs a ptr or slice",
   "'drop x' releases heap storage, so x must be a ptr or a slice (for fat str\n"
   "values owned by std/str helpers use 'str_drop'). Plain values own no\n"
   "storage and cannot be dropped.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo xs: slice<int> = make int[4]\n"
   "    drop xs      -- ok\n"
   "    drop 42      -- E024"
  },
  {"E025",
   "invalid extern declaration",
   "'extern ship' declarations describe C functions: they have no body, their\n"
   "parameters cannot be 'want' (C has no defaults), and their parameter and\n"
   "return types must map to C ABI types (int/int32/byte/float, str as a view,\n"
   "ptr<T>, and plain records for C structs).\n"
   "\n"
   "Example:\n"
   "\n"
   "    extern ship strlen(need s: ptr<byte>) -> int   -- ok\n"
   "    extern ship abs(need x: int = 0) -> int        -- E025: no 'want'"
  },
  {"E026",
   "import not found or misplaced",
   "'import \"path\"' must sit at the top level of a file and name a .truck file\n"
   "that exists relative to the importing file (or under a -I directory).\n"
   "Check the path spelling. Imports are loaded once per program; duplicate\n"
   "imports of the same file are shared, not an error.\n"
   "\n"
   "Example:\n"
   "\n"
   "    import \"std/io.truck\"          -- ok\n"
   "    ship main() -> int { deliver 0 }\n"
   "    import \"std/sys.truck\"         -- E026: imports come first"
  },
  {"E028",
   "use of moved resource",
   "Ownership of this resource was handed over ('transfer x', a move by\n"
   "assignment, or delivering it out) and the old variable was used anyway.\n"
   "After a move the source binding is invalid until it holds a new resource;\n"
   "the 'note:' under the error points at the statement that moved it.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo a: slice<int> = make int[10]\n"
   "    cargo b: slice<int> = transfer a\n"
   "    dispatch report(a.len)   -- E028: 'a' was moved here (see the note)\n"
   "\n"
   "Fix: use the new owner, or make a plain copy ('cargo alias = a'), since an\n"
   "alias never invalidates the source."
  },
  {"E029",
   "use of released resource",
   "'release x' (or an automatic disposal) already freed this resource and the\n"
   "program used it afterwards. The 'note:' under the error points at the\n"
   "statement that released it.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo a: slice<int> = make int[10]\n"
   "    release a\n"
   "    dispatch report(a.len)   -- E029: 'a' was released here\n"
   "\n"
   "Fix: use the resource before releasing it, or make it again."
  },
  {"E030",
   "invalid transfer or release",
   "Ownership rules narrow who may move or free a resource: globals cannot be\n"
   "transferred or released (they live for the whole program), borrowed\n"
   "('transit') parameters are views, not owners, immutable ('seal') resources\n"
   "cannot move, and a plain copy of an owned resource is an alias (the owner\n"
   "is the variable the copy came from, named in the message)."
  },
  {"E031",
   "view outlives its owner",
   "A str/record view built from an owned cargo local's storage escapes the\n"
   "function (delivered as a str, or stored into a record), but the owner is\n"
   "disposed of when the function exits, so the view would dangle.\n"
   "\n"
   "Example:\n"
   "\n"
   "    ship tag() -> str {\n"
   "      cargo b: StrBuf = dispatch buf_new()\n"
   "      dispatch buf_push_str(addr b, \"hi\")\n"
   "      deliver dispatch buf_view(addr b)   -- E031: b dies at the brace\n"
   "    }\n"
   "\n"
   "Fix: 'deliver dispatch buf_finish(addr b)' finishes the buffer and hands\n"
   "the str out with its own storage."
  },
  {"E032",
   "conflicting borrows",
   "Two borrows of the same resource overlap and at least one is exclusive\n"
   "('transit_mut'): a mutable borrow excludes every other borrow of the same\n"
   "resource during the call, and an immutable 'transit' may not overlap one.\n"
   "The same rule holds across 'dispatch ALL' members, which run on threads.\n"
   "\n"
   "Example:\n"
   "\n"
   "    dispatch setv(addr xs[0], 1)    -- transit_mut borrow of xs\n"
   "    dispatch setv(addr xs[1], 2)    -- E032: conflicts with the first"
  },
  {"E033",
   "release or drop of a borrowed or aliased resource",
   "The variable is not the owner: it is a 'transit' view, or a plain copy of\n"
   "an owned resource (the message names the owner). Releasing an alias would\n"
   "free the owner's storage while the owner still holds the cleanup duty.\n"
   "Release the owner instead, or 'transfer' from it.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo a: slice<int> = make int[4]\n"
   "    cargo b: slice<int> = a        -- alias\n"
   "    release b                      -- E033: release 'a' (the owner)"
  },
  {"E034",
   "view outlives its warehouse region",
   "Inside 'warehouse temporary { ... }' the compiler frees the region's\n"
   "resources at the closing brace. A view of such a resource must not leave\n"
   "the region (stored outside or delivered); it would dangle after the\n"
   "cleanup. Copy the data out or move the owner with 'transfer'."
  },
  {"E035",
   "ownership escapes its warehouse region",
   "An owned 'cargo' declared inside a warehouse region must not silently\n"
   "become the responsibility of code outside it (assigned to a variable whose\n"
   "region is outer). Move it explicitly with 'transfer x' so the escape is\n"
   "visible, or declare the destination inside the same region."
  },
  {"E036",
   "invalid manifest usage",
   "A manifest owns its fields as a unit: single fields cannot be reassigned\n"
   "or dropped on their own ('drop m.f' is E033, 'm.f = ...' is E036). Replace\n"
   "the whole manifest, release it, or move one field out permanently with\n"
   "'transfer m.f' (after which that field is E028 to use).\n"
   "\n"
   "Example:\n"
   "\n"
   "    manifest delivery { cargo product: int = 100 }\n"
   "    delivery.product = 5    -- E036"
  },
  {"E037",
   "'drop' of compiler-managed storage",
   "This expression is the address of something the generated cleanup already\n"
   "frees ('buf.ptr', a manifest field's storage, 'addr local'): dropping it\n"
   "would free the owner's memory a second time. Drop the owner itself\n"
   "('drop buf') or the whole manifest.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo b: StrBuf = dispatch buf_new()\n"
   "    drop b.ptr    -- E037\n"
   "    drop b        -- ok"
  },
  {"E040",
   "checklist or group has no requirements",
   "'check ALL / ANY / NONE { }' and every nested group must contain at least\n"
   "one requirement line: an empty checklist can never meaningfully pass.\n"
   "\n"
   "Example:\n"
   "\n"
   "    check ALL { }              -- E040\n"
   "    check ALL { \"ok\": true }   -- ok"
  },
  {"E041",
   "duplicate group name in a checklist",
   "Two nested groups in the same checklist level share one name. Group names\n"
   "identify their members in the CheckResult failures list, so each name must\n"
   "be unique per checklist level."
  },
  {"E042",
   "requirement must be bool",
   "Each requirement of a checklist must evaluate to bool. Like conditions,\n"
   "requirements accept no ints and no pointers; compare explicitly.\n"
   "\n"
   "Example:\n"
   "\n"
   "    check ALL {\n"
   "      \"have items\": count      -- E042 if count is int\n"
   "      \"have items\": count > 0  -- ok\n"
   "    }"
  },
  {"E043",
   "'passed'/'failed' handler misplaced or duplicated",
   "A checklist may have one 'passed' and one 'failed' handler, and every\n"
   "requirement (and group) must be written BEFORE the handlers, because the\n"
   "handlers run after the whole checklist is evaluated. Inside a handler,\n"
   "'result' holds the built-in CheckResult (total, passed, failed, failures)."
  },
  {"E044",
   "'route' needs a slice or str",
   "The collection after 'route x in' must be a slice<T> or a str (routed as\n"
   "bytes). Routing over other values has no iteration semantics; build a\n"
   "slice or iterate with 'until' / 'repeat'.\n"
   "\n"
   "Example:\n"
   "\n"
   "    route c in \"abc\" { ... }        -- ok (c: byte)\n"
   "    route n in 5 { ... }            -- E044"
  },
  {"E045",
   "'repeat' count must be int",
   "The count after 'repeat' must be an int. It is evaluated once, before the\n"
   "first iteration; a negative count traps at runtime.\n"
   "\n"
   "Example:\n"
   "\n"
   "    repeat 5 as i { ... }           -- ok\n"
   "    repeat \"5\" as i { ... }         -- E045"
  },
  {"E046",
   "'until' condition must be bool",
   "The condition of an 'until' loop must be bool. 'until' checks before every\n"
   "iteration and runs while the condition holds; invert the expression for\n"
   "while-style loops.\n"
   "\n"
   "Example:\n"
   "\n"
   "    cargo i: int = 0\n"
   "    until i >= 5 { i = i + 1 }      -- ok\n"
   "    until 5 { ... }                 -- E046"
  },
  {"E047",
   "'dispatch ALL' may only contain dispatch calls",
   "Every member of a 'dispatch ALL' group starts as its own thread, so each\n"
   "member must be a call ('dispatch f(...)' or a bare call inside the group).\n"
   "Statements that are not calls cannot run simultaneously.\n"
   "\n"
   "Example:\n"
   "\n"
   "    dispatch ALL {\n"
   "      work(a)            -- ok\n"
   "      cargo n: int = 1   -- E047\n"
   "    }"
  },
  {"E048",
   "dispatch group is empty",
   "A 'dispatch { }' or 'dispatch ALL { }' group must contain at least one\n"
   "call: an empty group has nothing to run."
  },
  {"E049",
   "'ANY'/'NONE' are not dispatch policies",
   "'dispatch' has two policies: 'dispatch { }' runs its members one at a time\n"
   "in order, and 'dispatch ALL { }' starts all of them together on threads\n"
   "and joins at the closing brace. ALL/ANY/NONE belong to 'check' checklists,\n"
   "not to dispatch groups."
  },
  {"E050",
   "'main' cannot be exported",
   "'main' is the process entry point: the compiler generates the real C main\n"
   "wrapper around it, so it cannot also be exported under its own name.\n"
   "\n"
   "Example:\n"
   "\n"
   "    export ship main() -> int   -- E050: remove 'export'\n"
   "    ship main() -> int          -- ok"
  },
};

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
    std::cout << "truck error codes\n\n";
    for (int n = 1; n <= 49; ++n) {
      char buf[8];
      snprintf(buf, sizeof buf, "E%03d", n);
      std::string c(buf), t = explainTitle(c);
      if (!t.empty()) std::cout << "  " << c << "  " << t << "\n";
    }
    std::cout << "\nUse --explain E0xx for the full explanation of a code.\n";
    return 0;
  }
  std::string t = explainTitle(code);
  if (t.empty()) {
    std::cerr << "truck: no explanation for '" << code << "' (--explain lists the codes)\n";
    return 2;
  }
  std::cout << code << ": " << t << "\n\n" << explainBody(code) << "\n";
  return 0;
}

static void usage() {
  std::cerr << "usage: truck [options] <file.truck>\n"
               "  -o <path>     output path (default: <file> executable)\n"
               "  -c            emit object file only\n"
               "  --emit-ll     emit textual LLVM IR (<file>.ll, or -o path)\n"
               "  -O0 -O1 -O2 -O3   optimization level (default -O2)\n"
               "  -mnative      target the host CPU (-march=native) for faster code\n"
               "  -I<dir>       extra import search directory (e.g. -I std)\n"
               "  -l<lib> -L<dir>   passed to the linker\n"
               "  --unchecked   remove slice bounds checks\n"
               "  --fast-math   relaxed float transforms (reassociation, no NaN/Inf, FMA)\n"
               "  --explain [E0xx]  explain an error code (without a code: list all)\n"
               "  --no-color    plain diagnostics even on a terminal (also NO_COLOR)\n"
               "  --color       force colored diagnostics\n"
               "  --dump-tokens print the token stream of one file and exit (for testing self-hosted lexers)\n"
               "  --dump-ast    print the AST of one file (imports not followed) and exit (for testing self-hosted parsers)\n"
               "  --dump-diags  type-check and print sorted diagnostics (file:line:col code message); exit 1 on error\n"
               "  --dump-typed  like --dump-diags, but with no errors print the AST with the resolved\n"
               "                type of every expression (for testing self-hosted sema)\n";
}

int main(int argc, char** argv) {
  std::string in, outPath, linkArgs;
  std::vector<std::string> incDirs;
  bool objOnly = false, emitLL = false, unchecked = false, dumpTokens = false, dumpAst = false;
  bool dumpDiags = false, dumpTyped = false;
  bool nativeCPU = false;
  bool fastMath = false;
  int optLevel = 2;
  int colorMode = 0;  // 0 auto, 1 force, -1 disable
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "-o" && i + 1 < argc) outPath = argv[++i];
    else if (a == "-c") objOnly = true;
    else if (a == "--emit-ll") emitLL = true;
    else if (a == "--unchecked") unchecked = true;
    else if (a == "--fast-math") fastMath = true;
    else if (a == "--color") colorMode = 1;
    else if (a == "--no-color") colorMode = -1;
    else if (a == "--dump-tokens") dumpTokens = true;
    else if (a == "--dump-ast") dumpAst = true;
    else if (a == "--dump-diags") dumpDiags = true;
    else if (a == "--dump-typed") dumpTyped = true;
    else if (a == "--explain") {
      // --explain [E0xx]: an optional next argument (not starting with '-')
      // names the code; without it, list all codes.
      std::string code;
      if (i + 1 < argc && argv[i + 1][0] != '-') code = argv[++i];
      return cmdExplain(code);
    }
    else if (a == "-O0") optLevel = 0;
    else if (a == "-O1") optLevel = 1;
    else if (a == "-O2") optLevel = 2;
    else if (a == "-O3") optLevel = 3;
    else if (a == "-mnative") nativeCPU = true;
    else if (a == "-h" || a == "--help") { usage(); return 0; }
    else if (a.rfind("-I", 0) == 0 && a.size() > 2) incDirs.push_back(a.substr(2));
    else if (a == "-I" && i + 1 < argc) incDirs.push_back(argv[++i]);
    else if ((a.rfind("-l", 0) == 0 || a.rfind("-L", 0) == 0) && a.size() > 2) linkArgs += " \"" + a + "\"";
    else if (!a.empty() && a[0] == '-') { std::cerr << "truck: unknown option " << a << "\n"; usage(); return 2; }
    else in = a;
  }
  if (in.empty()) { usage(); return 2; }

  // colored diagnostics: --color / --no-color win, then NO_COLOR and
  // CLICOLOR_FORCE, then whether stderr is a terminal (TERM=dumb stays plain)
  if (colorMode == 1) {
    g_color = true;
  } else if (colorMode == -1) {
    g_color = false;
  } else {
    const char* nc = std::getenv("NO_COLOR");
    const char* cf = std::getenv("CLICOLOR_FORCE");
    const char* tm = std::getenv("TERM");
    bool force = cf && *cf && std::string(cf) != "0";
    bool tty = isatty(2) && (!nc || !*nc) && (!tm || std::string(tm) != "dumb");
    g_color = force || tty;
  }

  if (dumpTokens) {  // token stream in the format used by self/lexdump.truck
    std::ifstream f(in, std::ios::binary);
    if (!f) { std::cerr << "truck: cannot open " << in << "\n"; return 2; }
    std::stringstream ss;
    ss << f.rdbuf();
    try {
      for (auto& t : lex(ss.str(), 0)) {
        std::cout << t.pos.line << ":" << t.pos.col << " ";
        switch (t.k) {
          case T::End: std::cout << "END"; break;
          case T::Ident: std::cout << "IDENT " << t.s; break;
          case T::Int: std::cout << "INT " << t.i; break;
          case T::Int32Lit: std::cout << "INT32 " << t.i; break;
          case T::Float: std::cout << "FLOAT " << t.s; break;
          case T::Str: std::cout << "STR " << t.s.size(); break;
          case T::Char: std::cout << "CHAR " << t.i; break;
          default:
            std::cout << (t.k >= T::KwCargo && t.k <= T::KwShr ? "KW " : "PUNCT ") << t.s;
        }
        std::cout << "\n";
      }
    } catch (CompileError& e) {
      std::cout << e.d.pos.line << ":" << e.d.pos.col << ": " << e.d.msg << "\n";
      return 1;
    }
    return 0;
  }

  if (dumpAst) {  // canonical AST text, compared against self/boxes.truck
    std::ifstream f(in, std::ios::binary);
    if (!f) { std::cerr << "truck: cannot open " << in << "\n"; return 2; }
    std::stringstream ss;
    ss << f.rdbuf();
    try {
      std::vector<Token> toks = lex(ss.str(), 0);
      std::set<std::string> names = {"str"};
      for (size_t i = 0; i + 1 < toks.size(); ++i)
        if (toks[i].k == T::KwRecord && toks[i + 1].k == T::Ident) names.insert(toks[i + 1].s);
      Boxes bx(toks, names);
      Program pr = bx.parse();
      if (bx.failed) {
        for (auto& e : bx.errs)
          std::cout << e.code << " " << e.pos.line << ":" << e.pos.col << ": " << e.msg << "\n";
        return 1;
      }
      std::cout << astProgram(pr);
    } catch (CompileError& e) {
      std::cout << e.d.code << " " << e.d.pos.line << ":" << e.d.pos.col << ": " << e.d.msg << "\n";
      return 1;
    }
    return 0;
  }

  if (dumpDiags || dumpTyped) return dumpDiagsOrTyped(in, incDirs, dumpTyped);

  // ---- front end ----
  Loader loader;
  loader.incDirs = incDirs;
  Program prog;
  try {
    prog = loader.loadAll(in);
  } catch (CompileError& e) {
    RenderCtx cx{&loader.files, &loader.srcs, nullptr};
    renderAll(cx, {e.d}, std::cerr);
    return 1;
  }
  if (!loader.parseDiags.empty()) {
    RenderCtx cx{&loader.files, &loader.srcs, nullptr};
    renderAll(cx, loader.parseDiags, std::cerr);
    return 1;
  }
  Sema sema;
  sema.run(prog);
  if (!sema.diags.empty()) {
    std::stable_sort(sema.diags.begin(), sema.diags.end(), [](const Diag& a, const Diag& b) {
      if (a.pos.file != b.pos.file) return a.pos.file < b.pos.file;
      return a.pos.line != b.pos.line ? a.pos.line < b.pos.line : a.pos.col < b.pos.col;
    });
    RenderCtx cx{&loader.files, &loader.srcs, &sema};
    renderAll(cx, sema.diags, std::cerr);
    return 1;
  }

  // ---- target ----
  ll::InitializeNativeTarget();
  ll::InitializeNativeTargetAsmPrinter();
  std::string err;
  ll::TargetOptions topt;
#if LLVM_VERSION_MAJOR >= 21
  ll::Triple TT(ll::sys::getDefaultTargetTriple());
#else
  std::string TT = ll::sys::getDefaultTargetTriple();
#endif
  const ll::Target* target = ll::TargetRegistry::lookupTarget(TT, err);
  if (!target) { std::cerr << "truck: " << err << "\n"; return 2; }
  // -mnative: resolve the host CPU in-process (this libLLVM does not accept
  // the literal "native" CPU name); fall back to generic on detection failure.
  std::string cpu = "generic";
  if (nativeCPU) {
    ll::StringRef host = ll::sys::getHostCPUName();
    if (!host.empty() && host != "generic") cpu = std::string(host);
  }
  // -O0 also lowers the backend to FastISel (like clang -O0), so -O0 builds are
  // fast; user code quality always comes from the -O level of the SAME run.
  ll::CodeGenOptLevel cgl =
      optLevel == 0 ? ll::CodeGenOptLevel::None : ll::CodeGenOptLevel::Default;
  std::unique_ptr<ll::TargetMachine> tm(target->createTargetMachine(
      TT, cpu, "", topt, ll::Reloc::PIC_, std::nullopt, cgl));

  // ---- LLVM IR ----
  CodeGen cg(sema, prog);
  cg.checked = !unchecked;
  cg.fastMath = fastMath;
  auto mod = cg.run(in, tm->createDataLayout());
  mod->setTargetTriple(TT);

  if (ll::verifyModule(*mod, &ll::errs())) {
    std::cerr << "truck: internal error: generated invalid IR\n";
    return 3;
  }

  // ---- optimize ----
  {
    ll::LoopAnalysisManager LAM;
    ll::FunctionAnalysisManager FAM;
    ll::CGSCCAnalysisManager CGAM;
    ll::ModuleAnalysisManager MAM;
    ll::PassBuilder PB(tm.get());
    PB.registerModuleAnalyses(MAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);
    ll::OptimizationLevel lvl = optLevel == 0   ? ll::OptimizationLevel::O0
                                : optLevel == 1 ? ll::OptimizationLevel::O1
                                : optLevel == 2 ? ll::OptimizationLevel::O2
                                                : ll::OptimizationLevel::O3;
    ll::ModulePassManager MPM =
        optLevel == 0 ? PB.buildO0DefaultPipeline(lvl) : PB.buildPerModuleDefaultPipeline(lvl);
    MPM.run(*mod, MAM);
  }

  std::string stem = in.substr(0, in.rfind('.'));
  if (emitLL) {
    std::string path = outPath.empty() ? stem + ".ll" : outPath;
    std::error_code ec;
    ll::raw_fd_ostream os(path, ec, ll::sys::fs::OF_Text);
    if (ec) { std::cerr << "truck: " << ec.message() << "\n"; return 2; }
    mod->print(os, nullptr);
    return 0;
  }

  // ---- machine code ----
  std::string objPath = objOnly ? (outPath.empty() ? stem + ".o" : outPath) : stem + ".truck.o";
  {
    std::error_code ec;
    ll::raw_fd_ostream dest(objPath, ec, ll::sys::fs::OF_None);
    if (ec) { std::cerr << "truck: " << ec.message() << "\n"; return 2; }
    ll::legacy::PassManager pm;
#if LLVM_VERSION_MAJOR >= 18
    auto ft = ll::CodeGenFileType::ObjectFile;
#else
    auto ft = ll::CGFT_ObjectFile;
#endif
    if (tm->addPassesToEmitFile(pm, dest, nullptr, ft)) {
      std::cerr << "truck: target cannot emit object files\n";
      return 3;
    }
    pm.run(*mod);
    dest.flush();
  }
  if (objOnly) return 0;

  std::string exe = outPath.empty() ? stem : outPath;
  std::string cmd = "cc \"" + objPath + "\" -o \"" + exe + "\"" + linkArgs +
                    " -rdynamic" + (cg.usesThreads ? " -pthread" : "");
  int rc = std::system(cmd.c_str());
  std::remove(objPath.c_str());
  if (rc != 0) { std::cerr << "truck: linking failed (" << cmd << ")\n"; return 3; }
  return 0;
}
