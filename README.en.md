# GraphBaseTool

[![CI](https://github.com/HateByFate/GraphBaseTool/actions/workflows/ci.yml/badge.svg)](https://github.com/HateByFate/GraphBaseTool/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)](CMakeLists.txt)

[Русский](README.md) | **English**

Weighted graphs and shortest paths in C++20: Dijkstra, A\*, Bellman-Ford and
Floyd-Warshall (sequential, parallel and bitset variants), a distance cache, a
CLI and reproducible benchmarks. One public header, `namespace routing`, no
mandatory Python and no vcpkg.

> Every number, image and GIF in this README comes from a real run on a specific
> machine. The stand, dataset and caveats live in
> [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md).

## Contents

- [Quick start](#quick-start)
- [Graph model and notation](#graph-model-and-notation)
- [Algorithms](#algorithms)
  - [Dijkstra](#dijkstra)
  - [A\*](#a)
  - [Bellman-Ford](#bellman-ford)
  - [Floyd-Warshall](#floyd-warshall)
- [Cache and invalidation](#cache-and-invalidation)
- [Semantics and invariants](#semantics-and-invariants)
- [CLI](#cli)
- [Integration](#integration)
- [Performance](#performance)
- [Tests and CI](#tests-and-ci)
- [Project layout](#project-layout)
- [Documentation](#documentation)

## Quick start

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

```cpp
#include <GraphBaseTool/graph.hpp>
#include <iostream>

int main() {
    routing::Graph graph;
    const auto a = graph.add_vertex();
    const auto b = graph.add_vertex();
    const auto c = graph.add_vertex();

    graph.add_edge({a, b, 3.0});
    graph.add_edge({b, c, 2.0});
    graph.add_edge({a, c, 10.0});

    std::cout << graph.dijkstra(a)[c] << '\n';  // 5
}
```

Windows (MSVC):

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Dependencies: `nlohmann_json` is required, `Catch2` 3 is only needed for tests,
OpenMP is optional. If a package is missing, CMake fetches it through
`FetchContent`.

CMake options: `GRAPHBASE_BUILD_TESTS`, `GRAPHBASE_BUILD_BENCHMARKS`,
`GRAPHBASE_BUILD_EXAMPLES`, `GRAPHBASE_BUILD_CLI`, `GRAPHBASE_USE_OPENMP`,
`GRAPHBASE_ENABLE_NATIVE`, `GRAPHBASE_ENABLE_SANITIZERS`.

## Graph model and notation

The graph is directed and weighted: $G = (V, E)$, $n = |V|$, $m = |E|$.
Every edge $e = (u, v)$ has a finite weight $w(u, v) \in \mathbb{R}$.
Parallel edges are not stored: a repeated `add_edge(u, v, w)` updates the weight.

A path $P = (v_0, v_1, \dots, v_k)$ has weight $w(P) = \sum_{i=0}^{k-1} w(v_i, v_{i+1})$.
The shortest-path distance is

$$
\delta(s, v) = \min_{P:\, s \to v} w(P),
\qquad \delta(s, v) = +\infty \text{ if no path exists.}
$$

Relaxing an edge $(u, v)$ is the core operation of every algorithm below:

$$
\text{if } d[v] > d[u] + w(u, v) \text{ then } d[v] \leftarrow d[u] + w(u, v).
$$

Storage is an adjacency list: $O(n + m)$ memory, iterating the outgoing edges of
a vertex costs $O(\deg^+(v))$.

## Algorithms

### Dijkstra

**Use when:** single source, all weights non-negative ($w \ge 0$).

The algorithm maintains a set $S$ of finalized vertices for which
$d[v] = \delta(s, v)$, and a priority queue keyed by $d$. Each step takes the
vertex with the smallest $d$, finalizes it and relaxes its outgoing edges.

**Why it is correct.** Let $u$ be the vertex with the smallest $d$ outside $S$.
Any other path from $s$ to $u$ leaves $S$ through some edge $(x, y)$, and its
weight is at least $d[x] + w(x, y) \ge d[u]$: weights are non-negative and
$d[x]$ is already exact. Hence no shorter path to $u$ exists, and $u$ can be
finalized.

The implementation is a binary heap with indexed access and decrease-key
(`IndexedMinHeap`), so the queue holds at most $n$ entries instead of up to $m$
duplicates produced by lazy deletion.

| | |
|---|---|
| Time | $O((n + m)\log n)$ |
| Memory | $O(n + m)$ for the graph, $O(n)$ for the queue and distances |
| Negative weights | `std::invalid_argument` — invalid input, not a reason to "fix" the algorithm |

<p align="center"><img src="docs/images/dijkstra_grid.gif" width="680" alt="Dijkstra trace"></p>

<p align="center"><img src="docs/images/perf_dijkstra.png" width="640" alt="Dijkstra scaling"></p>

```cpp
const std::vector<double> distances = graph.dijkstra(start);
// distances[v] == +inf if v is unreachable from start
```

In the 12×8 grid demo, green vertices are finalized, yellow ones are the search
frontier, and the red ring marks the current vertex. Frames are produced by
`examples/dijkstra_trace.cpp`; the final distances and the route are checked
against `Graph::dijkstra`, so the picture cannot diverge from the library.

### A\*

**Use when:** one source and one goal, with an admissible heuristic.

A\* orders the queue by the estimate

$$
f(v) = g(v) + h(v),
$$

where $g(v)$ is the known cost from the start and $h(v)$ estimates the remaining
cost to the goal. Two standard guarantees:

- **admissibility:** $h(v) \le \delta(v, \text{goal})$ for all $v$;
- **consistency:** $h(u) \le w(u, v) + h(v)$ for every edge, $h(\text{goal}) = 0$.

Admissibility makes the path optimal. Consistency gives more: a vertex is never
re-expanded, and every vertex is expanded at most once. With $h \equiv 0$,
A\* degenerates to Dijkstra.

The heuristic is a template parameter, not a `std::function`: no allocations and
no type erasure on the hot path. If the heuristic returns `NaN` or `Inf`, the
method throws `std::invalid_argument` — otherwise the queue comparator would be
violated. An inconsistent heuristic may produce a suboptimal path; that is the
caller's responsibility, but not UB.

| | |
|---|---|
| Time | worst case $O((n + m)\log n)$; usually less thanks to $h$ |
| Memory | $O(n + m)$ |
| Constraint | non-negative weights, as in Dijkstra |

<p align="center"><img src="docs/images/astar_grid.gif" width="680" alt="A* trace on a grid with obstacles"></p>

<p align="center"><img src="docs/images/perf_astar.png" width="640" alt="A* scaling"></p>

```cpp
auto manhattan = [](std::size_t from, std::size_t to) {
    // on a grid with up/down/left/right moves
    return static_cast<double>(std::abs(row(from) - row(to)) +
                               std::abs(col(from) - col(to)));
};

const std::vector<std::size_t> path = graph.a_star(start, goal, manhattan);
```

The demo is a 16×10 grid with walls: green vertices are closed, yellow ones are
in the open set, grey cells are walls, and the red ring marks the current vertex.
The path cost is checked both against `Graph::dijkstra` and `Graph::a_star`.

> In `benchmarks/performance_test.cpp` A\* is called with a **zero** heuristic
> and early exit at the goal: an honest worst case for A\*, not an informed
> search. That is why its numbers below are lower than Dijkstra's — thanks to
> stopping at the goal.

### Bellman-Ford

**Use when:** single source, weights may be negative, and you need an answer
about negative cycles.

The algorithm performs $n - 1$ full rounds of edge relaxation:

$$
d^{(0)}[s] = 0,\quad d^{(0)}[v] = \infty \ (v \ne s),
$$

$$
d^{(i)}[v] = \min\Bigl(d^{(i-1)}[v],\ \min_{(u,v)\in E}\bigl(d^{(i-1)}[u] + w(u,v)\bigr)\Bigr).
$$

**Invariant.** After $i$ rounds, $d[v]$ is at most the weight of the shortest
path from $s$ to $v$ with exactly $i$ edges. Every simple path has at most
$n - 1$ edges, so after $n - 1$ rounds $d[v] = \delta(s, v)$ if there is no
negative cycle. The formula above describes synchronous rounds; in-place
updates within a round only speed up convergence and do not change the result.

**Negative cycle.** If after $n - 1$ rounds some edge $(u, v)$ satisfies
$d[u] + w(u, v) < d[v]$, then a reachable negative-weight cycle exists:
distances can decrease indefinitely. The `has_negative_cycle` flag must be
correct; when it is set, `distances` is not a promise of shortest paths.

| | |
|---|---|
| Time | $O(n \cdot m)$ |
| Memory | $O(n + m)$ |
| Returns | `{distances, has_negative_cycle}` |

<p align="center"><img src="docs/images/bellman_ford.gif" width="760" alt="Bellman-Ford rounds"></p>

<p align="center"><img src="docs/images/perf_bellman_ford.png" width="640" alt="Bellman-Ford scaling"></p>

```cpp
const auto [distances, has_negative_cycle] = graph.bellman_ford(source);
if (has_negative_cycle) {
    // distances are not shortest-path distances
}

// Search a cycle in any component (virtual source):
const bool any_cycle = graph.has_negative_cycle();
const std::vector<std::size_t> cycle = graph.get_negative_cycle();
```

The demo is the classic graph with negative edges but no negative cycle: one
frame per round, green edges are improvements in the current round, red ones are
negative weights. `examples/negative_weights.cpp` shows a practical case: FX
arbitrage via the weight $-\log(\text{rate})$.

### Floyd-Warshall

**Use when:** all-pairs shortest paths, weights may be negative.

Dynamic programming over the set of allowed intermediate vertices. The initial
matrix is

$$
D^{(0)}[i][j] = \begin{cases}
0, & i = j,\\
w(i, j), & (i, j) \in E,\\
+\infty, & \text{otherwise}.
\end{cases}
$$

The transition through vertex $k$:

$$
D^{(k)}[i][j] = \min\bigl(D^{(k-1)}[i][j],\ D^{(k-1)}[i][k] + D^{(k-1)}[k][j]\bigr).
$$

After $k = n$ the matrix holds $\delta(i, j)$ for every pair. Replacing
$D^{(k-1)}[k][j]$ with $D^{(k)}[k][j]$ in the transition does not change the
result (a path through $k$ cannot improve itself), so the update can be done in
place — which the library does.

A negative cycle shows up as $D[i][i] < 0$: the matrix stops being a matrix of
shortest distances. Unreachable pairs stay `infinity`, not zero or garbage; the
diagonal is `0` (except vertices on a negative cycle).

| Variant | Time | Memory | Notes |
|---|---|---|---|
| `floyd_warshall` | $O(n^3)$ | $O(n^2)$ | sequential, vectorizable inner loop |
| `floyd_warshall_parallel(t)` | $O(n^3 / p)$ | $O(n^2)$ | rows are independent within step $k$; `t = 0` uses hardware parallelism |
| `floyd_warshall_bitset` | $O(n^3 / 64)$ | $O(n^2 / 64)$ | reachability only, `DynamicBitset` without the 64-vertex limit |

<p align="center"><img src="docs/images/floyd_warshall.gif" width="560" alt="Floyd-Warshall matrix D^(k) step by step"></p>

<p align="center"><img src="docs/images/perf_floyd_warshall.png" width="640" alt="Floyd-Warshall: sequential and parallel"></p>

```cpp
const std::vector<std::vector<double>> distances = graph.floyd_warshall();
const auto parallel = graph.floyd_warshall_parallel(4);  // 0 — all cores
const std::vector<routing::DynamicBitset> reach = graph.floyd_warshall_bitset();
```

The demo is a $7 \times 7$ matrix with a negative edge: each frame highlights in
yellow the cells improved at step $k$, in red the current row and column, and in
dark grey the unreachable pairs. The final matrix is checked against
`Graph::floyd_warshall`.

## Cache and invalidation

`enable_caching(true)` turns on Dijkstra's distance cache: the result for a
source $s$ is stored and returned without recomputation until the graph changes.

The cache is invalidated on **any** graph mutation: `add_vertex`, `add_edge`,
`remove_edge`, `update_edge_weight` and loading from a file. This is an
invariant, not an "invalidate sometimes" heuristic: a stale distance is a
silently wrong answer. `clear_cache()` clears it explicitly.

```cpp
graph.enable_caching(true);

auto d1 = graph.dijkstra(0);        // computes and caches
auto d2 = graph.dijkstra(0);        // cache hit
graph.update_edge_weight(0, 1, 42.0);  // cache is dropped
auto d3 = graph.dijkstra(0);        // recomputes
```

The cache and profiling counters are `mutable`; the class is not thread-safe.

## Semantics and invariants

| Rule | Behaviour |
|---|---|
| Vertex indices | `std::size_t`; out of range — `std::out_of_range` |
| Weights | finite only; `NaN`/`Inf` — `std::invalid_argument` |
| `dijkstra`, `a_star` | non-negative weights; a negative edge — `std::invalid_argument` |
| `a_star` | the heuristic must return a finite number; otherwise `std::invalid_argument` |
| `bellman_ford` | returns `{distances, has_negative_cycle}`; with a cycle distances are not shortest |
| `floyd_warshall*` | $n \times n$ matrix, diagonal `0`, unreachable pairs — `infinity` |
| Repeated `add_edge` | updates the existing edge weight |
| Cache | invalidated on every graph mutation |
| Thread safety | none; reads and mutations from different threads need external synchronization |
| Profiling memory | `memory_delta` is an RSS increase, not an absolute; `0` where unavailable |

`get_current_memory_usage()` reads `/proc/self/statm` on Linux, uses
`GetProcessMemoryInfo` on Windows, and returns `0` elsewhere — that means
"measurement unavailable", not "no memory is used".

## CLI

`graphbase` is a thin wrapper over the library: it reads a graph from JSON or
DOT and prints an algorithm result as JSON. Integration from any language is
`subprocess` plus `json.loads`, no bindings.

```bash
./build/bin/graphbase dijkstra --graph map.json --from 0 --to 4
./build/bin/graphbase bellman-ford --graph rates.json --from 0
./build/bin/graphbase floyd-warshall --graph map.dot --from 3
./build/bin/graphbase info --graph map.dot
```

Example output:

```json
{
  "schema_version": 1,
  "algorithm": "dijkstra",
  "graph": { "vertices": 5, "edges": 6 },
  "source": 0,
  "distances": [0.0, 3.0, 1.0, 4.0, 7.0],
  "target": 4,
  "path": [0, 2, 1, 3, 4],
  "path_weight": 7.0
}
```

- Input: `.json` (an array of `{from, to, weight}` edges or `{"edges": [...]}`)
  or `.dot`/`.gv` (a Graphviz subset, `digraph` only).
- Unreachable vertices are `null`: `Infinity` is not valid JSON.
- Only `dijkstra --to` returns a path; with negative weights the library does
  not promise one.
- Exit codes: `0` — success, `1` — arguments, `2` — input data, `3` — I/O.

The Python wrapper without bindings is `integrations/python/graphbase_cli.py`
(standard library only):

```python
from graphbase_cli import GraphBase

cli = GraphBase()  # build/bin/graphbase, $GRAPHBASE_BIN or an explicit path
result = cli.dijkstra([(0, 1, 2.5), (1, 2, 1.0)], source=0, target=2)
print(result["distances"], result["path"])  # [0.0, 2.5, 3.5] [0, 1, 2]
```

## Integration

**CMake package** (`find_package` + `GraphBaseTool::GraphBaseTool`, no
`add_subdirectory`):

```cmake
find_package(GraphBaseTool CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE GraphBaseTool::GraphBaseTool)
```

**C++ example** `integrations/cpp` is a separate consumer project: streets from
DOT, coordinates from CSV, a delivery order via Dijkstra, legs via A\* with a
data-derived heuristic, and a recomputation after `update_edge_weight` that
verifies cache invalidation.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j"$(nproc)"
cmake -S integrations/cpp -B build-cpp -DCMAKE_PREFIX_PATH="$PWD/build"
cmake --build build-cpp -j"$(nproc)"
./build-cpp/delivery_router integrations/cpp/data/city.dot \
    integrations/cpp/data/city_coords.csv 0 4 7 11
```

Details: [`integrations/cpp/README.md`](integrations/cpp/README.md) and
[`integrations/python/README.md`](integrations/python/README.md).

## Performance

All numbers below are the median of 7 `performance_test` runs on this machine:

| Parameter | Value |
|---|---|
| CPU | Intel Core i5-8400 @ 2.80 GHz |
| OS | Linux 6.12, Debian 13 |
| Compiler | GCC 14.2, `-O3` |
| OpenMP | enabled, 4 threads for `floyd_warshall_parallel` |
| Dataset | deterministic, seed `20261203`, $2n$ edges |
| Runs per point | 7 |

| Operation | $n = 1000$, $m = 2000$ | Complexity | Memory |
|---|---:|---|---|
| `dijkstra` | 0.066 ms | $O((n+m)\log n)$ | $O(n + m)$ |
| `a_star` (zero $h$) | 0.014 ms | $O((n+m)\log n)$ | $O(n + m)$ |
| `bellman_ford` | 0.112 ms | $O(n \cdot m)$ | $O(n)$ |
| `floyd_warshall` | 113.9 ms | $O(n^3)$ | $O(n^2)$ |
| `floyd_warshall_parallel` | 33.4 ms | $O(n^3 / p)$ | $O(n^2)$ |
| `negative_cycle` | 0.017 ms | $O(n \cdot m)$ | $O(n)$ |

<p align="center"><img src="docs/images/perf_overview.png" width="760" alt="All main operations"></p>

The chart is a separate run of the same medians, so its points may differ from
the table within the run-to-run spread.

**How to read it.** The axes are logarithmic, so polynomial growth looks like a
straight line. Dijkstra, A\* and Bellman-Ford on a sparse $m = 2n$ graph stay in
the fractions of a millisecond; Floyd-Warshall is cubic and costs about 0.1 s at
$n = 1000$, or about 0.03 s on 4 threads with the parallel version.

**Caveats that make the numbers honest:**

- one machine and one compiler; absolute values will differ elsewhere;
- each point is one algorithm call including `profile_operation` overhead
  (reading `/proc/self/statm`), which is a noticeable share for very fast calls;
- run-to-run spread is noticeable (up to ~30% at some points); `*_optimized`
  entries are aliases of `dijkstra`/`a_star`, not separate implementations;
- comparison with Boost.Graph, `networkx` and `python-igraph` is in
  [`docs/COMPARISON.md`](docs/COMPARISON.md) and comes from a different run, so
  numbers across documents must not be compared.

Reproduce:

```bash
python3 scripts/make_perf_report.py --runs 7    # docs/PERFORMANCE.md
.venv/bin/python scripts/make_plots.py --runs 7 # charts in docs/images/
python3 scripts/check_baseline.py               # "did it get worse?"
```

## Tests and CI

```bash
ctest --test-dir build --output-on-failure
./build/bin/graph_test
./build/bin/performance_test
```

`ctest` registers 10 checks: `graph_test` (59 Catch2 cases: graph + DOT),
`cli_test` (11 cases), the Python CLI wrapper, the benchmark and five examples.
Plus `cpp_integration_test` — building the consumer example through
`find_package` and checking A\* against Dijkstra and cache invalidation.

Edge cases covered: empty graph, single vertex, self-loop, parallel edges,
unreachable pairs, negative cycle, parallel Floyd on a large $n$, CSV/JSON/DOT
loaders.

CI — GitHub Actions: Linux (GCC, C++20), Windows (MSVC), a separate
`ASan + UBSan` job, benchmark JSON schema validation, `cmake --install` and a
C++ example build against the installed package.

## Project layout

```text
GraphBaseTool/
├── include/GraphBaseTool/graph.hpp   # the only public header
├── src/graph.cpp                     # implementation
├── cli/                              # graphbase CLI
├── tests/                            # Catch2: graph, dot, cli
├── examples/
│   ├── road_routing.cpp
│   ├── negative_weights.cpp
│   ├── grid_astar.cpp
│   ├── dijkstra_trace.cpp            # Dijkstra SVG frames
│   ├── trace_algorithms.cpp          # A*, BF, FW SVG frames
│   └── svg_canvas.hpp                # shared headless SVG
├── integrations/{cpp,python}/
├── benchmarks/                       # JSON schema, Boost/networkx/igraph comparison
├── scripts/
│   ├── render_demo.py                # SVG -> GIF
│   ├── make_plots.py                 # PNG charts
│   ├── make_perf_report.py
│   └── check_baseline.py
├── docs/
│   ├── ARCHITECTURE_AND_API.md
│   ├── PERFORMANCE.md
│   ├── COMPARISON.md
│   ├── ROADMAP.md
│   └── images/                       # GIFs and PNGs used by this README
└── CMakeLists.txt
```

## Documentation

- Architecture and API: [`docs/ARCHITECTURE_AND_API.md`](docs/ARCHITECTURE_AND_API.md)
- Performance and baseline: [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md)
- Comparison with other libraries: [`docs/COMPARISON.md`](docs/COMPARISON.md)
- Roadmap: [`docs/ROADMAP.md`](docs/ROADMAP.md)
- Changelog: [`CHANGELOG.md`](CHANGELOG.md)

## License

MIT — see [`LICENSE`](LICENSE).
