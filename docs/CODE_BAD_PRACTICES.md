# Anti-Patterns: Bad Practices to Avoid in Modern C++

## 1. Legacy Memory & Resource Management

**Avoid naked new and delete:** Manual memory management easily leads to memory leaks and dangling pointers. Instead, embrace Resource Acquisition Is Initialization (RAII) and use smart pointers like `std::make_unique` or `std::make_shared`.

**Avoid C-style arrays:** Standard raw arrays (`int arr[10]`) decay into raw pointers when passed to functions, losing their size information. Use `std::array` for fixed-size containers and `std::vector` for dynamic ones.

**Avoid malloc and free:** These functions do not invoke object constructors or destructors. They have no place in modern C++ unless you are writing custom low-level allocators.

## 2. "C with Classes" & Java Dialect

**Avoid treating C++ like C:** Relying heavily on macros for constants, using null-terminated char* arrays instead of `std::string` or `std::string_view`, and omitting namespaces are habits that bypass C++'s type safety.

**Avoid treating C++ like Java:** C++ features efficient value semantics. You do not need to create every single object on the heap using pointers just because that is how garbage-collected languages operate.

**Avoid using namespace std; in header files:** Doing this pollutes the global namespace of any file that includes your header, frequently causing hard-to-debug name collisions.

## 3. Fragile & Unsafe Language Features

**Avoid raw pointer arithmetic:** Modifying pointers directly bypasses bounds checking and is a primary driver of buffer overflows and lifetime safety errors.

**Avoid old-style C casts:** Writing `(int)my_variable` forces a conversion without compile-time checks. Use explicit, safer C++ casts like `static_cast`, `const_cast`, or `reinterpret_cast`.

**Avoid NULL or 0 for null pointers:** Always use `nullptr`. It is strongly typed and prevents accidental function overload mismatches where an integer is expected instead of a pointer.

**Avoid std::vector<bool> if you need standard element references:** This container is heavily optimized as a bit-field. Because individual bits cannot be directly pointed to via standard references, it behaves differently than every other standard vector and can break templates.

## 4. Dispatch Without Names

**Avoid branch chains for lookups:** A run of `if (name == "A") ... if (name == "B") ...` is a table written as code. Each miss pays one comparison per branch, which hurts in a hot path such as a script `__index`, and nothing can enumerate the names. Use a sorted `constexpr` array with `std::ranges::lower_bound`, a hash map built once, or a `switch` on an enum. Then other code can read the same table, so a second list cannot go stale.

**Avoid integer selectors:** `case 0:`, `case 1:` and `magic == 2` say nothing about what the value means, and a reordered table breaks them without a compiler error. Use an `enum class` for the values. Switch on the enum with every enumerator listed and no `default:`, so `-Wswitch` finds a missing case. Where an API wants an `int` (QuickJS `magic`, a C callback), pass `static_cast<int>(Enum::Name)`. Wire formats, file formats and hardware codes keep their numbers, but each number gets a named constant.

**Finding them:** `just smellscan` (`mono.tools/smellscan`) reports string-comparison chains (`compare-chain`), integer `case` labels (`magic-switch`) and integer QuickJS magic rows (`magic-def`). It reads text, so treat each finding as a place to look. Parsers of external formats and tests are often correct as they are.

## 5. Work Without a Change

**Avoid doing again what nothing changed:** Code that runs in every frame or tick has to ask first whether its input is new. Keep the revision the result was built from and compare it. Walk the rows that changed (`EachChanged<const T>`, `TakeMembership`) instead of testing every row to find them. Do one batch over all worlds instead of one small job for each.

**Avoid writing the same value again:** A write moves the component's version, so every reader does its work again. Compare first, then write through `GetMutableImmediate<T>`. A walk with a mutable `T &` counts as a write to every row, and readers such as replication compare all rows from then on.

**Finding them:** `just updates ID` runs a demo and lists what it updated for nothing. `just updates-audit` reads the source for the same shapes, so treat each finding as a place to look. [`PROFILING.md`](PROFILING.md#what-is-updated-in-a-frame) has the marks, the verdicts and the ways out.
