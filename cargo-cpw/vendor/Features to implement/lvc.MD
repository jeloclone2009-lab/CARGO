LVC — Logistics Verification Control

Category: Control Flow
Status: Core Design
Purpose: Define how Logistics evaluates operational requirements, repeats operations, and manages execution flow.

---

1. Design Philosophy

Logistics Verification Control (LVC) provides structured mechanisms for controlling program execution.

Its design is inspired by real-world logistics operations:

- Shipments must satisfy requirements before proceeding.
- Routes process multiple packages or destinations.
- Repetitive operations follow schedules or fixed quantities.
- Continuous operations remain active until their purpose is fulfilled.
- Failed requirements should be identifiable and reportable.

LVC consists of two primary subsystems:

Subsystem| Responsibility
Checklist Validation| Evaluate requirements and determine operational outcomes.
Loop Control| Manage repeated execution and iteration.

LVC is a native language feature, not a standard library.

---

2. Checklist Validation

2.1 Basic Syntax

The "check" construct evaluates a collection of named requirements.

check ALL {
    "Minimum age": age >= 18
    "Valid identification": has_id
    "Verified account": account_verified

    passed {
        dispatch grant_access()
    }

    failed {
        dispatch report(result)
    }
}

Structure

Element| Responsibility
"check"| Begins checklist evaluation.
"ALL", "ANY", "NONE"| Defines the evaluation policy.
Requirement name| Identifies a requirement.
":"| Separates the name from its expression.
"passed"| Executes when the checklist succeeds.
"failed"| Executes when the checklist fails.
"result"| Provides the evaluation result.

Both outcome handlers are optional.

2.2 Evaluation Policies

ALL

Every requirement must pass.

check ALL {
    "Payment received": payment_received
    "Inventory available": inventory_available
    "Address verified": address_verified

    passed {
        dispatch process_order()
    }

    failed {
        dispatch report(result)
    }
}

ANY

At least one requirement must pass.

check ANY {
    "Cash payment": cash_available
    "Card payment": card_available
    "Digital payment": digital_payment_available

    passed {
        dispatch accept_payment()
    }

    failed {
        dispatch request_payment()
    }
}

NONE

No requirement may pass.

check NONE {
    "Account blocked": account_blocked
    "Account suspended": account_suspended

    passed {
        dispatch continue_operation()
    }

    failed {
        dispatch restrict_operation()
    }
}

2.3 Evaluation Rules

1. Every requirement is evaluated exactly once.
2. Evaluation never stops after the first failure.
3. All successful requirements are recorded.
4. All failed requirements are recorded.
5. Requirements are evaluated in declaration order.
6. The selected policy determines the final outcome.
7. Only one outcome handler executes.

2.4 CheckResult

The "result" variable is implicitly available inside both outcome handlers.

It is read-only.

record CheckResult {
    total: int
    passed: int
    failed: int
    failures: slice<CheckFailure>
}

record CheckFailure {
    name: str
    requirement_index: int
}

Example:

check ALL {
    "Valid account": account_valid
    "Payment confirmed": payment_confirmed
    "Stock available": stock_available

    passed {
        dispatch fulfill_order()
    }

    failed {
        dispatch report_failures(result.failures)
    }
}

The "requirement_index" is zero-based.

2.5 Nested Groups

Groups allow independent evaluation policies inside a parent checklist.

check ALL {
    group customer ALL {
        "Customer exists": customer_exists
        "Customer verified": customer_verified
    }

    group payment ANY {
        "Cash available": cash_available
        "Card available": card_available
    }

    group security NONE {
        "Account blocked": account_blocked
        "Account suspended": account_suspended
    }

    passed {
        dispatch process_order()
    }

    failed {
        dispatch report(result)
    }
}

Group rules:

- Each group has its own evaluation policy.
- A group contributes its final result as one requirement to its parent.
- Nested failures retain their hierarchical location.
- Each expression executes exactly once.

2.6 Validation Diagnostics

The compiler must reject:

- Empty checklists.
- Missing requirement names.
- Invalid evaluation policies.
- Duplicate group names within the same checklist.
- Invalid expressions.
- Outcome handlers in invalid positions.

Runtime results must preserve the names and order of failed requirements.

---

3. Loop Control

Loop control provides mechanisms for repeating operations.

The initial design contains four constructs:

Construct| Purpose
"route"| Iterate through a collection.
"repeat"| Execute a fixed number of times.
"until"| Repeat until a condition becomes true.
"cycle"| Execute continuously.

---

3.1 "route" — Collection Iteration

Processes each item in a collection.

route product in products {
    dispatch inspect(product)
}

Index-based iteration:

route index, product in products {
    dispatch inspect(index, product)
}

Rules:

- Items are processed in collection order.
- Each item is visited once.
- The iteration variable is scoped to the loop body.
- The initial implementation uses a fixed iteration range.
- Modifying the collection during iteration must not silently change the iteration range.

3.2 "repeat" — Fixed Repetition

Executes a block a specified number of times.

repeat 5 {
    dispatch process_package()
}

With an iteration variable:

repeat 5 as attempt {
    dispatch process_package(attempt)
}

Rules:

- The count is evaluated once before execution.
- A count of zero executes no iterations.
- Negative counts are invalid.
- The iteration variable is scoped to the loop body.
- Iteration begins at zero when an iteration variable is provided.

3.3 "until" — Condition-Controlled Iteration

Repeats an operation until a condition becomes true.

until shipment_delivered {
    dispatch transport_shipment()
}

Rules:

- The condition is evaluated before each iteration.
- If the condition is already true, the body does not execute.
- The condition is reevaluated after each completed iteration.
- The loop terminates when the condition becomes true.

3.4 "cycle" — Continuous Iteration

Runs continuously until explicitly terminated.

cycle {
    dispatch receive_orders()
    dispatch process_orders()
    dispatch update_inventory()
}

Rules:

- The body repeats continuously.
- Termination requires an explicit loop-control operation.
- Normal completion of the body begins another iteration.
- The compiler must not assume that a cycle terminates naturally.

---

4. Loop Control Operations

The proposed loop-control operations are:

Operation| Purpose
"skip"| Skip the remaining body of the current iteration.
"abort"| Terminate the current loop.
"handoff"| End the current iteration and proceed to the next one.

Example:

route package in packages {
    check ALL {
        "Package valid": package.valid
        "Destination available": package.destination_available

        passed {
            dispatch process_package(package)
        }

        failed {
            dispatch report(result)
            skip
        }
    }
}

Control behavior

- "skip" does not terminate the entire loop.
- "abort" terminates the nearest enclosing loop.
- "handoff" ends the current iteration immediately.
- In nested loops, operations target the nearest enclosing loop by default.

Implementation note: "skip" and "handoff" currently have overlapping proposed behavior. Their final distinction should be settled before compiler implementation.

---

5. Nested Loops

Loops may contain other loops.

route warehouse in warehouses {
    route package in warehouse.packages {
        dispatch inspect(package)
    }
}

Rules:

- Each loop has its own iteration scope.
- Nested loops execute independently.
- Loop-control operations target the nearest enclosing loop by default.
- An inner loop's termination must not automatically terminate its parent.

---

6. Combining Checklists and Loops

Checklist validation and loop control are composable.

A checklist can determine whether an item should be processed during iteration.

route package in packages {
    check ALL {
        "Package registered": package.registered
        "Package inspected": package.inspected
        "Destination verified": package.destination_verified

        passed {
            dispatch ship(package)
        }

        failed {
            dispatch quarantine(package, result)
        }
    }
}

A loop can also perform repeated attempts until a delivery succeeds.

repeat 3 as attempt {
    dispatch attempt_delivery()

    check ALL {
        "Delivery completed": delivery_completed
        "Recipient confirmed": recipient_confirmed

        passed {
            abort
        }

        failed {
            dispatch record_attempt(result)
        }
    }
}

These constructs remain independent language features. Neither is implemented as an ordinary function call.

---

7. Compiler Implementation

LVC must be implemented as native compiler functionality.

7.1 Lexer

Recognize the following keywords:

Checklist

- "check"
- "ALL"
- "ANY"
- "NONE"
- "group"
- "passed"
- "failed"

Loops

- "route"
- "repeat"
- "until"
- "cycle"

Loop control

- "skip"
- "abort"
- "handoff"

7.2 Parser

The parser must support:

- Checklist declarations.
- Named requirements.
- Nested checklist groups.
- Outcome handlers.
- Collection iteration.
- Fixed-count iteration.
- Condition-controlled iteration.
- Continuous loops.
- Nested loops.
- Loop-control statements.

7.3 Semantic Analysis

The semantic analyzer must validate:

- Checklist policies.
- Requirement expressions.
- Group declarations.
- Outcome handler placement.
- Collection iteration types.
- Repetition counts.
- Loop condition types.
- Loop-control scope.
- Correct variable lifetimes.

7.4 Intermediate Representation

The compiler should represent checklist and loop constructs as explicit control-flow structures.

Checklist generation:

1. Evaluate requirements in declaration order.
2. Store their outcomes.
3. Construct "CheckResult".
4. Determine the final policy result.
5. Branch to the appropriate outcome handler.

Loop generation:

1. Establish the loop's entry point.
2. Evaluate the relevant iteration or termination condition.
3. Execute the body.
4. Handle loop-control operations.
5. Return to the appropriate loop entry or exit point.

The implementation must preserve source evaluation order and ensure expressions are not unintentionally duplicated.

---

8. Design Constraints

The initial LVC implementation must follow these principles:

1. Checklist evaluation is exhaustive.
2. Every requirement executes exactly once.
3. Failure reports preserve requirement names and declaration order.
4. Outcome handlers are mutually exclusive.
5. Loop iteration follows deterministic rules.
6. Loop variables have defined scopes.
7. Nested loops are supported.
8. Loop-control operations respect lexical nesting.
9. Checklist and loop constructs are compiler-native.
10. Both the bootstrap compiler and self-hosted compiler must implement equivalent semantics.

---

9. Future Extensions

Potential future additions:

- Named reusable checklist definitions.
- Reusable validation templates.
- Hierarchical failure reports.
- Dynamic routing and collection modification rules.
- Explicitly labeled loop targets.
- Scheduled and time-based iteration.
- Parallel route processing.
- More advanced loop-control operations.

These are extensions, not requirements for the initial implementation.

---

10. Final Design Summary

Subsystem| Construct| Role
Checklist| "check ALL"| All requirements must pass.
Checklist| "check ANY"| At least one requirement must pass.
Checklist| "check NONE"| No requirement may pass.
Checklist| "group"| Nested validation policy.
Outcome| "passed"| Successful execution handler.
Outcome| "failed"| Failure execution handler.
Iteration| "route"| Process collection items.
Iteration| "repeat"| Fixed number of repetitions.
Iteration| "until"| Repeat until a condition is true.
Iteration| "cycle"| Continuous repetition.
Loop control| "skip"| Skip current iteration.
Loop control| "abort"| Terminate current loop.
Loop control| "handoff"| Proceed to the next iteration.

LVC — Logistics Verification Control

The central principle is that execution should be organized around operational requirements and repeatable procedures. Checklists determine whether operations may proceed; loops determine how operations are repeated.