Logistics — Custody and Memory Management System

Technical Design Specification & Implementation Guide

Feature: Logistics Custody System (LCS)
Status: Approved for implementation
Target: Logistics Programming Language
Compiler: C++ Bootstrap Compiler and Self-Hosted Compiler
Backend: LLVM IR

---

1. Overview

1.1 Purpose

The Logistics Custody System (LCS) is a memory ownership and resource management model inspired by real-world logistics operations.

Its purpose is to establish predictable resource ownership, controlled access, safe ownership transfers, and deterministic resource disposal.

The central philosophy is:

«Every resource must have an identifiable owner, a valid custody state, and a clearly defined lifecycle.»

Instead of relying on garbage collection, Logistics should use deterministic resource management enforced primarily at compile time.

1.2 Design Philosophy

The system uses logistics operations as conceptual representations of programming operations.

Logistics concept| Programming concept
Warehouse| Memory region
Cargo| Owned resource
Transit| Temporary borrowing
Transfer| Ownership movement
Manifest| Grouped ownership
Release| Resource disposal
Return| End of temporary borrowing
Custody| Ownership tracking

These are not merely renamed programming concepts. They define the conceptual structure of the language's resource management system.

---

2. Core Language Features

2.1 Cargo — Unique Ownership

"cargo" declares an owned variable.

Syntax:

cargo name: type = value

Example:

cargo age: int = 18
cargo username: str = "Jelo"
cargo numbers: slice<int> = make int[100]

Rules:

1. Every owned resource has exactly one owner.
2. A variable cannot be declared twice within the same scope.
3. Ownership must be explicitly transferred to another variable.
4. An owner remains responsible for its resource until transfer or release.
5. Owned resources are automatically disposed of when their owning scope ends, unless transferred elsewhere.

Example of invalid declaration:

cargo age: int = 18
cargo age: int = 20

Expected diagnostic:

ERROR: E0XX
Duplicate ownership declaration: 'age'
An owner with this name already exists in this scope.

Assignment is different from redeclaration:

cargo age: int = 18

age = 20

This is valid because the existing owner is being updated, not redeclared.

Implementation guidance

The semantic analyzer must distinguish:

- Variable declaration.
- Variable assignment.
- Ownership transfer.
- Resource disposal.

Do not treat ordinary assignment as a new ownership declaration.

---

2.2 Transit — Temporary Borrowing

"transit" provides temporary access to an existing resource without transferring ownership.

Syntax:

transit type

Example:

ship inspect(need item: transit str) -> void {
    print(item)
}

Usage:

cargo product: str = "Processor"

dispatch inspect(product)

Rules:

1. Transit does not create a new owner.
2. The original owner remains responsible for the resource.
3. The borrowed resource cannot outlive its owner.
4. A borrowed resource cannot be explicitly released by the borrower.
5. The borrower cannot transfer ownership of the borrowed resource.
6. Immutable transit does not permit mutation of the underlying resource.

The compiler must track the duration of every borrow.

Mutable transit

A future extension may introduce:

transit_mut type

Mutable transit permits modification while requiring exclusive mutable access.

Rules:

- Multiple immutable transits may coexist.
- Mutable transit must be exclusive.
- Immutable transit cannot coexist with mutable transit.
- The owner cannot be accessed incompatibly while mutable transit is active.

Do not implement mutable transit until the basic borrowing system is stable.

---

2.3 Transfer — Ownership Movement

"transfer" moves ownership from one variable to another.

Syntax:

cargo destination: type = transfer source

Example:

cargo shipment: slice<int> = make int[100]

cargo destination: slice<int> = transfer shipment

After transfer:

- "destination" becomes the new owner.
- "shipment" becomes invalid.
- The allocation is not duplicated.
- The previous owner cannot access the resource.

Invalid example:

cargo shipment: slice<int> = make int[100]

cargo destination: slice<int> = transfer shipment

print(shipment[0])

Expected diagnostic:

ERROR: E0XX
Use of moved resource: 'shipment'
Ownership has been transferred to 'destination'.

Implementation guidance

The compiler should represent ownership movement as a state transition.

shipment: OWNED
    |
    | transfer
    v
shipment: MOVED
destination: OWNED

A transfer must not generate an additional allocation or copy of the underlying resource.

For LLVM IR generation, transferring a pointer-based resource should generally involve moving its ownership metadata and preserving the pointer value, not duplicating its allocation.

---

2.4 Manifest — Grouped Ownership

"manifest" groups multiple owned resources under one ownership scope.

Syntax:

manifest name {
    declarations
}

Example:

manifest delivery {
    cargo product: int = 100
    cargo quantity: int = 50
    cargo destination: str = "Davao"
}

Access:

delivery.product
delivery.quantity
delivery.destination

Rules:

1. A manifest owns its declared resources.
2. Resources inside a manifest follow normal ownership rules.
3. Destroying a manifest disposes of its remaining owned resources.
4. A resource cannot be accessed after its manifest is destroyed.
5. Borrowing a manifest or its fields must respect the manifest's lifetime.
6. Ownership must not silently escape the manifest's lifetime.

Initial implementation restriction

For the first implementation, avoid supporting partial ownership transfers from manifests.

A transfer of an entire manifest should be supported before transferring individual fields.

This simplifies resource accounting and prevents complicated partial-destruction states.

---

2.5 Release — Explicit Resource Disposal

"release" explicitly disposes of an owned resource.

Syntax:

release variable

Example:

cargo shipment: slice<int> = make int[100]

release shipment

After release:

- The allocation is deallocated.
- The owner becomes invalid.
- Further access is rejected.
- A second release is rejected.

Invalid example:

cargo shipment: slice<int> = make int[100]

release shipment
release shipment

Expected diagnostic:

ERROR: E0XX
Resource already released: 'shipment'

Automatic disposal

Explicit release is not mandatory for every allocation.

When an owning variable leaves its scope, Logistics automatically disposes of its remaining resources.

Example:

ship process() -> void {
    cargo numbers: slice<int> = make int[100]

    numbers[0] = 50
}

When "process" ends, "numbers" is automatically released.

The compiler should generate cleanup operations for every owned resource.

Cleanup must happen in reverse declaration order to ensure predictable destruction.

---

2.6 Warehouse — Memory Regions

"warehouse" defines a memory region with a specific lifetime.

Syntax:

warehouse name {
    declarations
}

Example:

warehouse temporary {
    cargo numbers: slice<int> = make int[100]
    cargo total: int = 500
}

When execution leaves the warehouse:

- All remaining owned resources are disposed of.
- Its allocations become invalid.
- References cannot escape the warehouse if doing so would violate their lifetime.

Warehouse rules

1. Every warehouse has a defined lifetime.
2. Resources allocated within it belong to that region unless explicitly transferred into a valid longer-lived owner.
3. A resource cannot outlive the region that owns its allocation.
4. References to warehouse-owned resources cannot escape their valid lifetime.
5. Nested warehouses are permitted.

Example:

warehouse outer {
    cargo total: int = 100

    warehouse inner {
        cargo temporary: int = 50
    }

    print(total)
}

The inner warehouse is destroyed before the outer warehouse.

Future optimization

Warehouse allocation may eventually use arena allocation.

Instead of individually freeing every allocation, the compiler/runtime could release an entire region in one operation.

This is a future optimization, not a requirement for the first implementation.

---

3. Ownership State Model

The compiler must track the state of each owned resource.

Required states:

State| Description
OWNED| Resource has a valid owner
BORROWED| Resource is temporarily accessed
MOVED| Ownership has been transferred
RELEASED| Resource has been disposed of
INVALID| Resource cannot be accessed

The compiler should distinguish the resource's ownership state from the number of active borrows.

A resource can remain owned while being borrowed.

3.1 State transitions

             ALLOCATION
                  |
                  v
                OWNED
               /     \
              /       \
         BORROW       TRANSFER
            |            |
            v            v
         BORROWED       MOVED
            |
            | RETURN
            v
          OWNED

OWNED
  |
  | RELEASE
  v
RELEASED

OWNED
  |
  | SCOPE EXIT
  v
AUTOMATIC DISPOSAL

A moved or released resource cannot return to OWNED through ordinary assignment.

A new allocation or valid ownership transfer is required.

---

4. Ownership and Borrowing Rules

The Custody Analyzer must enforce the following invariants.

Rule| Requirement
Unique ownership| One owner per owned allocation
No use after move| Moved resources cannot be accessed
No use after release| Released resources cannot be accessed
Borrow validity| Borrowed resources must remain alive
Borrow exclusivity| Mutable borrowing must be exclusive
No premature release| Active borrows prevent disposal
Lifetime validity| References cannot outlive their resources
Deterministic cleanup| Owned resources are disposed of predictably

These rules must be enforced before LLVM IR generation.

---

5. Compiler Architecture

Introduce a dedicated compiler subsystem called:

Custody Analyzer

It should be separate from the existing type checker.

The type checker answers:

"What type is this expression?"

The Custody Analyzer answers:

"Who owns this resource, what is its current state, and is this operation permitted?"

5.1 Proposed compilation pipeline

TRUCK SOURCE
     |
     v
   LEXER
     |
     v
   PARSER
     |
     v
     AST
     |
     v
  SEMANTIC ANALYZER
     |
     +------ TYPE CHECKER
     |
     +------ CUSTODY ANALYZER
     |
     +------ LIFETIME CHECKER
     |
     v
 OWNERSHIP-VALIDATED IR
     |
     v
 IR GENERATOR
     |
     v
 LLVM IR
     |
     v
 LLVM BACKEND

The Custody Analyzer should operate on typed AST information.

It must not depend on LLVM-specific implementation details.

5.2 Suggested internal structures

Illustrative C++ design:

enum class CustodyState {
    Owned,
    Moved,
    Released,
    Invalid
};

enum class AccessKind {
    Immutable,
    Mutable
};

struct BorrowInfo {
    AccessKind access;
    int scope_id;
    bool active;
};

struct OwnershipInfo {
    std::string name;
    Type* type;

    CustodyState state;

    int scope_id;
    int region_id;

    bool is_mutable;
    bool is_heap_allocated;

    std::vector<BorrowInfo> borrows;
};

Additional structures may be introduced for:

- Manifest ownership.
- Warehouse regions.
- Ownership transfer records.
- Cleanup registration.
- Lifetime relationships.

These structures are architectural suggestions. Adapt them to the existing compiler's symbol and type representations rather than duplicating existing systems.

---

6. Parser and AST Integration

The lexer and parser must recognize the new syntax.

New keywords:

cargo
transit
transit_mut
transfer
manifest
release
warehouse

"transit_mut" is reserved for the future mutable-borrowing extension.

6.1 Proposed AST nodes

CargoDeclaration
TransitType
TransferExpression
ManifestDeclaration
ReleaseStatement
WarehouseDeclaration

The AST should preserve source locations for diagnostics.

6.2 Grammar guidance

Illustrative grammar:

cargo_decl:
    "cargo" IDENT ":" TYPE "=" expression

transfer_expr:
    "transfer" IDENT

release_stmt:
    "release" IDENT

manifest_decl:
    "manifest" IDENT "{" declarations "}"

warehouse_decl:
    "warehouse" IDENT "{" declarations "}"

transit_type:
    "transit" TYPE

Function parameter syntax must be integrated with the existing "need" and "want" grammar.

Do not redesign unrelated Logistics syntax to accommodate this feature.

---

7. IR Generation and Runtime

The compiler should generate LLVM IR only after custody validation succeeds.

7.1 Allocation

cargo data: slice<int> = make int[100]

Generate the appropriate allocation operation and register the allocation for cleanup.

7.2 Transfer

cargo destination: slice<int> = transfer data

Transfer ownership without duplicating the allocation.

Update cleanup registration:

- Remove the old owner's cleanup responsibility.
- Register the new owner's cleanup responsibility.

7.3 Release

release data

Generate deallocation and invalidate the owner.

Remove its automatic cleanup responsibility to prevent double-free.

7.4 Scope cleanup

Every scope must have a cleanup plan.

Example:

ship calculate() -> int {
    cargo a: slice<int> = make int[10]
    cargo b: slice<int> = make int[20]

    deliver 0
}

Conceptually, the generated cleanup should be:

function_exit:
    release b
    release a
    return 0

This must also work for:

- Early returns.
- Nested scopes.
- Conditional branches.
- Loop exits.
- Break statements.
- Continue statements.

Avoid generating duplicate cleanup operations along different control-flow paths.

7.5 Resource cleanup and LLVM

Use the existing allocation and deallocation mechanisms where possible.

Do not assume every resource requires "free".

Different resource types may eventually require different cleanup operations.

Consider a compiler-level destructor or cleanup-function mechanism for future extensibility.

---

8. Diagnostics

Introduce dedicated custody-related diagnostics.

Suggested errors:

Code| Description
E027| Duplicate ownership declaration
E028| Use after ownership transfer
E029| Use after resource release
E030| Invalid ownership transfer
E031| Borrow outlives owner
E032| Conflicting mutable borrow
E033| Resource released while borrowed
E034| Invalid warehouse lifetime
E035| Ownership escapes its region
E036| Invalid manifest ownership
E037| Resource cleanup conflict

These codes are proposed. Check the existing diagnostic registry before assigning them permanently.

Diagnostics should include:

- Error location.
- Resource name.
- Previous ownership location, where available.
- Current custody state.
- Suggested correction.

Example:

ERROR E028: Use after ownership transfer

Resource: shipment

Ownership was transferred to:
    destination

Invalid access:
    shipment[0]

The previous owner no longer controls this resource.

---

9. Implementation Roadmap

Implement the system incrementally.

Phase 1 — Unique ownership

- Implement "cargo" ownership registration.
- Reject duplicate declarations in the same scope.
- Distinguish declaration from assignment.
- Track owned resources.
- Implement basic scope cleanup.

Completion condition: Ordinary owned variables cannot be duplicated or accessed after disposal.

Phase 2 — Ownership transfer

- Implement "transfer".
- Track moved resources.
- Reject use after transfer.
- Update cleanup responsibilities.
- Support function returns that transfer ownership.

Completion condition: Ownership can move without duplicating allocations or causing double-free.

Phase 3 — Transit

- Implement immutable borrowing.
- Track active borrows.
- Reject borrowing released or moved resources.
- Reject release while borrowing is active.
- Validate borrow lifetimes.

Completion condition: Borrowing is safe and does not change ownership.

Phase 4 — Warehouse

- Implement nested memory regions.
- Track region lifetimes.
- Generate region cleanup.
- Reject invalid references escaping their region.

Completion condition: Warehouse resources are cleaned up deterministically.

Phase 5 — Manifest

- Implement grouped ownership.
- Track member resources.
- Generate reverse-order cleanup.
- Support whole-manifest ownership transfer.
- Validate manifest lifetimes.

Completion condition: A manifest can safely own and dispose of multiple resources.

Phase 6 — Advanced safety

- Add mutable borrowing.
- Improve control-flow lifetime analysis.
- Add more precise diagnostics.
- Optimize cleanup generation.
- Introduce optional runtime debugging instrumentation.

Completion condition: The ownership system handles complex control flow and resource interactions reliably.

---

10. Testing Requirements

Create a dedicated custody test suite.

Suggested organization:

tests/
    custody/
        valid/
            cargo_basic.truck
            cargo_assignment.truck
            transfer_basic.truck
            transit_basic.truck
            manifest_basic.truck
            warehouse_basic.truck
            nested_warehouse.truck

        invalid/
            duplicate_cargo.truck
            use_after_transfer.truck
            use_after_release.truck
            release_while_borrowed.truck
            borrow_outlives_owner.truck
            invalid_region_escape.truck
            conflicting_borrow.truck

        runtime/
            automatic_cleanup.truck
            transfer_cleanup.truck
            early_return_cleanup.truck
            nested_cleanup.truck

Every test should specify whether compilation is expected to succeed or fail.

Also verify:

1. No double-free.
2. No memory leaks in tested ownership paths.
3. No use-after-free.
4. Correct cleanup order.
5. Correct behavior across early returns.
6. Correct behavior in loops and conditional branches.
7. Identical semantic behavior between the C++ and self-hosted compilers.

Use differential testing to compare both implementations.

Do not consider the feature complete merely because example programs compile.

---

11. Bootstrap and Self-Hosting Requirements

Logistics has two compiler implementations:

- C++ bootstrap compiler.
- Self-hosted Logistics compiler.

Both must implement the same custody rules.

Implementation order:

1. Implement the feature in the C++ bootstrap compiler.
2. Add corresponding syntax and semantic support to the self-hosted compiler.
3. Compile the self-hosted compiler with the bootstrap compiler.
4. Compile it again with the resulting self-hosted compiler.
5. Compare compiler behavior and generated LLVM IR.
6. Run the complete regression suite.

The two implementations must not silently disagree about ownership semantics.

---

12. Design Restrictions

During implementation, observe these restrictions:

1. Do not replace the existing compiler architecture.
2. Do not rewrite unrelated language features.
3. Do not introduce garbage collection.
4. Do not silently duplicate heap allocations during ownership transfer.
5. Do not allow references to outlive their resources.
6. Do not generate cleanup operations that cause double-free.
7. Do not implement all features in one large change.
8. Preserve existing Logistics programs wherever their behavior is compatible with the new safety rules.
9. Keep the C++ and self-hosted implementations consistent.
10. Add tests for every newly implemented rule.

If an existing language feature conflicts with the new ownership model, document the conflict and resolve it explicitly rather than silently changing its behavior.

---

13. Future Ideas — Not Required for Initial Implementation

The following ideas may extend Logistics later.

Feature| Concept
"inventory"| Inspect currently owned resources
"route"| Specify a resource's transfer destination
"dispatch"| Initiate an ownership transfer protocol
"receive"| Accept transferred ownership
"inspect"| Validate resource state
"quarantine"| Temporarily restrict resource access
"reclaim"| Recover resources through a defined return protocol

These are exploratory concepts, not approved syntax requirements.

Potential future optimizations:

- Arena allocation for warehouses.
- Resource pooling.
- Allocation tracking in debug builds.
- Compile-time resource accounting.
- Region-based memory optimization.
- Improved LLVM cleanup optimization.

---

14. Final Design Principle

Logistics should treat memory management as a resource custody problem.

Every resource must have:

- An identifiable owner.
- A valid lifetime.
- Controlled access.
- A defined transfer procedure.
- A deterministic disposal procedure.

The Custody Analyzer should enforce these rules at compile time.

The ultimate goal is to make resource management predictable without requiring programmers to manually track every pointer operation.

Logistics — Every resource has a destination. Every resource has a custodian.