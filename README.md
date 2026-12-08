# raden

English | [日本語](README.ja.md)

> **Beta**: The API may change without notice.

raden is an optimization solver for scheduling, routing and assignment problems, written in C++20 and distributed as a header-only library. It is based on Constraint-Based Local Search (CBLS) and designed to be used by AI agents.

## Features

- **Highly optimized incremental evaluation**: When evaluating a neighbor, only the parts affected by the change are recomputed, and the library takes care of rolling changes back.
- **Designed for AI agents**: You can build a model by freely combining decision variables, expressions, constraints and objectives, and the API is hard to misuse.
- **Safeguards against bugs**
  - Strong type system: Contracts are enforced through types, argument shapes and checks, so mistakes are stopped where they happen.
  - Consistency check: Incremental results are compared with a full recomputation (`ConsistencyCheck`).
  - Independent checker: Separately from the search, every constraint is re-evaluated from the input values to verify the solution (`audit::Checker`).
- **Human-readable logs**: The structure of the model and the progress of the optimization are written to logs in a form that is easy for people to read. You can understand the model design and how the optimization progressed from the logs, without closely reviewing the source code the AI generated.

With precise error detection, human-readable logs, highly optimized algorithms, and the freedom to plug in your own logic, raden is recommended as the core of an agent harness for building mathematical optimization systems.

## Example

[`examples/jobshop`](examples/jobshop) solves the job-shop benchmarks ft06 (reaches the optimum, 55) and ft10 (937–941 against the optimum 930), and keeps every output of the run: the model definition, the solver log, the progress of the objective, and an independent audit of the schedule, including one that catches a deliberately broken schedule.

## Usage

Just tell your AI agent: "Build an optimization program using raden."

There is no documentation of features or usage. If you want to know something, have your agent read the code and explain it.

> **Note**: The comments in the source code are written in Japanese. AI agents read them without trouble, so working through an agent as described above is unaffected.

## Requirements

- A C++20 compiler
- Boost 1.90.0 (headers only)
- spdlog 1.17.0
- libpq from PostgreSQL 18.3 (optional; only needed for `raden/io/postgres.h`)

Add `src` to your include path; headers are included as `#include "raden/..."`.

## License

[Apache License 2.0](LICENSE)

Copyright 2026 Kouhei Oka (岡 航平)
