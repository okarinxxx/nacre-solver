# Example: job-shop scheduling

English | [日本語](README.ja.md)

This example solves the classic job-shop benchmarks ft06 and ft10 with raden, and keeps every output of the run in [`results/`](results). You can check the claims in the top-level README from these files without building anything.

Each job is a fixed sequence of operations, and each operation needs one machine for a given time. A machine runs one operation at a time. The goal is to finish all jobs as early as possible (minimize the makespan).

## Results

| Instance | Size | Known optimum | raden | Moves | Time |
|---|---|---|---|---|---|
| ft06 | 6 jobs × 6 machines | 55 | **55** (seeds 1–3) | 200,000 | 0.5 s |
| ft10 | 10 jobs × 10 machines | 930 | **937–941** (seeds 1–5, 0.8–1.2% above) | 20,000,000 | about 85 s |

Single thread, Windows, MSVC 19.50 Release, AMD Ryzen 7 7800X3D. A run is deterministic for a given seed. ft10, published in 1963, was not solved to proven optimality until 1989; plain simulated annealing gets within about 1% of the optimum.

## What each output shows

| File | What it shows |
|---|---|
| [`model.md`](results/ft10/model.md) | The model definition, written by the library: decision and derived variables, the objective, the moves, and how the nodes connect. You can review the model's design without reading the code. |
| [`solve.log`](results/ft10/solve.log) | The run, narrated by the library. It starts with the consistency check (incremental results compared with full recomputation on 1,000 random moves) and then follows the search. |
| [`progress.csv`](results/ft10/progress.csv) | The objective, best value, acceptance rate and temperature every 10,000 moves. |
| [`schedule.csv`](results/ft10/schedule.csv) | The schedule found: start and end of every operation. |
| [`audit.md`](results/ft10/audit.md) | An independent check of that schedule. It restates the problem's rules from the instance data, without the optimization model, and judges the reported start and end times. |
| [`audit_broken.md`](results/ft10/audit_broken.md) | The same check on a copy of the schedule with one operation moved one time unit earlier. It names the machine and the two operations that overlap. |

> **Note**: The library writes its reports in Japanese. A short glossary: 満たす = satisfied, 違反 = violated, 重なる = overlap, 始 / 終 = start / end, 決定変数 = decision variables, 派生変数 = derived variables, 近傍 = moves, 整合性チェック = consistency check.

## The code

[`main.cpp`](main.cpp) is about 290 lines, with comments in English and Japanese, and these parts carry the ideas:

- **The model** (`BuildModel`): the only decision is a global order of all operations. `ForwardScheduling` turns that order into start and end times, where each operation starts after the previous operation of its job and the previous operation on its machine. After a move, raden recomputes only the operations it affects.
- **The audit** (`Audit`): four rules written as formulas over the instance data and the reported times. They share no code with the model, so a bug in the model cannot hide itself.

## Build and run

You need CMake, a C++20 compiler, and the headers of Boost 1.90.0 and spdlog 1.17.0.

```sh
cmake -S examples/jobshop -B build/jobshop -DCMAKE_BUILD_TYPE=Release \
      -DBOOST_INCLUDE_DIR=/path/to/boost/include -DSPDLOG_INCLUDE_DIR=/path/to/spdlog/include
cmake --build build/jobshop --config Release
build/jobshop/jobshop examples/jobshop/data/ft10.txt out/ft10 20000000 1
```

The arguments are the instance, the output directory, the number of moves (default 1,000,000) and the seed (default 1).

## Data

ft06 and ft10 are from H. Fisher and G. L. Thompson (1963), *Probabilistic learning combinations of local job-shop scheduling rules*, in J. F. Muth and G. L. Thompson (eds.), *Industrial Scheduling*, Prentice Hall. The files in [`data/`](data) are taken from J. E. Beasley's [OR-Library](https://people.brunel.ac.uk/~mastjjb/jeb/orlib/jobshopinfo.html).
