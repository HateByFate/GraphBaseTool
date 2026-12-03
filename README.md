# GraphBaseTool

[![CI](https://github.com/HateByFate/GraphBaseTool/actions/workflows/ci.yml/badge.svg)](https://github.com/HateByFate/GraphBaseTool/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)](CMakeLists.txt)

**Русский** | [English](README.en.md)

Взвешенные графы и кратчайшие пути на C++20: Dijkstra, A\*, Bellman-Ford и
Floyd-Warshall (последовательный, параллельный и bitset-вариант), кэш
расстояний, CLI и воспроизводимые бенчмарки. Один публичный заголовок,
`namespace routing`, без обязательного Python и без vcpkg.

> Числа, картинки и GIF в этом README получены из реальных прогонов на
> конкретном стенде. Стенд, датасет и оговорки — в
> [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md).

## Содержание

- [Быстрый старт](#быстрый-старт)
- [Модель графа и обозначения](#модель-графа-и-обозначения)
- [Алгоритмы](#алгоритмы)
  - [Dijkstra](#dijkstra)
  - [A\*](#a)
  - [Bellman-Ford](#bellman-ford)
  - [Floyd-Warshall](#floyd-warshall)
- [Кэш и инвалидация](#кэш-и-инвалидация)
- [Семантика и инварианты](#семантика-и-инварианты)
- [CLI](#cli)
- [Интеграция](#интеграция)
- [Производительность](#производительность)
- [Тесты и CI](#тесты-и-ci)
- [Структура проекта](#структура-проекта)
- [Документация](#документация)

## Быстрый старт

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

Зависимости: `nlohmann_json` обязательна, `Catch2` 3 нужна только для тестов,
OpenMP опционален. Если пакета нет в системе, CMake подтянет его через
`FetchContent`.

Опции CMake: `GRAPHBASE_BUILD_TESTS`, `GRAPHBASE_BUILD_BENCHMARKS`,
`GRAPHBASE_BUILD_EXAMPLES`, `GRAPHBASE_BUILD_CLI`, `GRAPHBASE_USE_OPENMP`,
`GRAPHBASE_ENABLE_NATIVE`, `GRAPHBASE_ENABLE_SANITIZERS`.

## Модель графа и обозначения

Граф — ориентированный, взвешенный: $G = (V, E)$, $n = |V|$, $m = |E|$.
Каждое ребро $e = (u, v)$ имеет конечный вес $w(u, v) \in \mathbb{R}$.
Кратные рёбра не хранятся: повторный `add_edge(u, v, w)` обновляет вес.

Путь $P = (v_0, v_1, \dots, v_k)$ имеет вес $w(P) = \sum_{i=0}^{k-1} w(v_i, v_{i+1})$.
Кратчайшее расстояние:

$$
\delta(s, v) = \min_{P:\, s \to v} w(P),
\qquad \delta(s, v) = +\infty \text{, если пути нет.}
$$

Релаксация ребра $(u, v)$ — основная операция всех алгоритмов ниже:

$$
\text{if } d[v] > d[u] + w(u, v) \text{ then } d[v] \leftarrow d[u] + w(u, v).
$$

Хранение — список смежности: память $O(n + m)$, перебор исходящих рёбер
вершины за $O(\deg^+(v))$.

## Алгоритмы

### Dijkstra

**Когда:** один источник, все веса неотрицательны ($w \ge 0$).

Алгоритм поддерживает множество зафиксированных вершин $S$, для которых
$d[v] = \delta(s, v)$, и очередь с приоритетом по $d$. На каждом шаге берётся
вершина с минимальным $d$, фиксируется и релаксируются её исходящие рёбра.

**Почему это корректно.** Пусть $u$ — вершина с минимальным $d$ вне $S$.
Любой другой путь из $s$ в $u$ выходит из $S$ через какое-то ребро $(x, y)$,
и его вес не меньше $d[x] + w(x, y) \ge d[u]$: веса неотрицательны, а $d[x]$
уже точное. Значит, более короткого пути до $u$ нет, и $u$ можно фиксировать.

Реализация — двоичная куча с индексированным доступом и decrease-key
(`IndexedMinHeap`), поэтому очередь хранит не более $n$ записей, а не до $m$
дубликатов, как при ленивом удалении.

| | |
|---|---|
| Время | $O((n + m)\log n)$ |
| Память | $O(n + m)$ для графа, $O(n)$ для очереди и расстояний |
| Отрицательные веса | `std::invalid_argument` — это ошибка входных данных, а не повод «доработать» алгоритм |

<p align="center"><img src="docs/images/dijkstra_grid.gif" width="680" alt="Трассировка Дейкстры"></p>

<p align="center"><img src="docs/images/perf_dijkstra.png" width="640" alt="Масштабирование Дейкстры"></p>

```cpp
const std::vector<double> distances = graph.dijkstra(start);
// distances[v] == +inf, если v недостижима из start
```

В демо на сетке 12×8 зелёные вершины зафиксированы, жёлтые — фронт поиска,
красный контур — текущая вершина. Кадры считает `examples/dijkstra_trace.cpp`;
итоговые расстояния и маршрут сверяются с `Graph::dijkstra`, поэтому картинка
не может разойтись с библиотекой.

### A\*

**Когда:** один источник и одна цель, есть допустимая эвристика.

A\* упорядочивает очередь по оценке

$$
f(v) = g(v) + h(v),
$$

где $g(v)$ — известная стоимость пути от старта, $h(v)$ — оценка оставшегося
пути до цели. Две стандартные гарантии:

- **допустимость:** $h(v) \le \delta(v, \text{goal})$ для всех $v$;
- **согласованность:** $h(u) \le w(u, v) + h(v)$ для каждого ребра, $h(\text{goal}) = 0$.

Допустимость даёт оптимальный путь. Согласованность даёт более сильное:
вершина не раскрывается повторно, и каждая вершина раскрывается не более
одного раза. При $h \equiv 0$ A\* вырождается в Dijkstra.

Эвристика — параметр шаблона, а не `std::function`: на горячем пути нет
аллокаций и стирания типа. Если эвристика вернёт `NaN` или `Inf`, метод
бросает `std::invalid_argument` — иначе компаратор очереди нарушил бы порядок.
Несогласованная эвристика может дать неоптимальный путь; это ответственность
вызывающего кода, но не UB.

| | |
|---|---|
| Время | в худшем случае $O((n + m)\log n)$; на практике меньше за счёт $h$ |
| Память | $O(n + m)$ |
| Ограничение | веса неотрицательны, как у Dijkstra |

<p align="center"><img src="docs/images/astar_grid.gif" width="680" alt="Трассировка A* на сетке с препятствиями"></p>

<p align="center"><img src="docs/images/perf_astar.png" width="640" alt="Масштабирование A*"></p>

```cpp
auto manhattan = [](std::size_t from, std::size_t to) {
    // для сетки с ходами вверх/вниз/влево/вправо
    return static_cast<double>(std::abs(row(from) - row(to)) +
                               std::abs(col(from) - col(to)));
};

const std::vector<std::size_t> path = graph.a_star(start, goal, manhattan);
```

Демо — сетка 16×10 со стенами: зелёные вершины раскрыты, жёлтые — в открытом
множестве, серые — стены, красный контур — текущая вершина. Стоимость пути
сверяется и с `Graph::dijkstra`, и с `Graph::a_star`.

> В `benchmarks/performance_test.cpp` A\* вызывается с **нулевой** эвристикой
> и ранним выходом в цели: это честный худший случай для A\*, а не
> «информированный» поиск. Поэтому его цифры в таблице ниже ниже, чем у
> Dijkstra, — за счёт остановки в цели.

### Bellman-Ford

**Когда:** один источник, веса могут быть отрицательными; нужен ответ про
отрицательный цикл.

Алгоритм делает $n - 1$ раунд полной релаксации всех рёбер:

$$
d^{(0)}[s] = 0,\quad d^{(0)}[v] = \infty \ (v \ne s),
$$

$$
d^{(i)}[v] = \min\Bigl(d^{(i-1)}[v],\ \min_{(u,v)\in E}\bigl(d^{(i-1)}[u] + w(u,v)\bigr)\Bigr).
$$

**Инвариант.** После $i$ раундов $d[v]$ не больше веса кратчайшего пути из $s$
в $v$ ровно с $i$ рёбрами. Любой простой путь содержит не более $n - 1$ рёбер,
значит, после $n - 1$ раунда $d[v] = \delta(s, v)$, если отрицательного цикла нет.
Формула выше описывает синхронные раунды; обновление «на месте» внутри раунда
лишь ускоряет сходимость и не меняет итог.

**Отрицательный цикл.** Если после $n - 1$ раунда находится ребро $(u, v)$, для
которого $d[u] + w(u, v) < d[v]$, то достижимый цикл отрицательного веса
существует: расстояние можно уменьшать неограниченно. Флаг
`has_negative_cycle` обязан быть корректным; при нём `distances` — не
обещание кратчайших путей.

| | |
|---|---|
| Время | $O(n \cdot m)$ |
| Память | $O(n + m)$ |
| Возврат | `{distances, has_negative_cycle}` |

<p align="center"><img src="docs/images/bellman_ford.gif" width="760" alt="Раунды Bellman-Ford"></p>

<p align="center"><img src="docs/images/perf_bellman_ford.png" width="640" alt="Масштабирование Bellman-Ford"></p>

```cpp
const auto [distances, has_negative_cycle] = graph.bellman_ford(source);
if (has_negative_cycle) {
    // расстояния не являются кратчайшими путями
}

// Поиск цикла в любой компоненте (виртуальный источник):
const bool any_cycle = graph.has_negative_cycle();
const std::vector<std::size_t> cycle = graph.get_negative_cycle();
```

Демо — классический граф с отрицательными рёбрами, но без отрицательного
цикла: по кадру на раунд, зелёные рёбра — улучшения текущего раунда, красные —
отрицательные веса. `examples/negative_weights.cpp` показывает прикладной
случай: арбитраж на курсах валют через вес $-\log(\text{rate})$.

### Floyd-Warshall

**Когда:** кратчайшие пути между всеми парами, веса могут быть отрицательными.

Динамическое программирование по множеству разрешённых промежуточных вершин.
Начальная матрица:

$$
D^{(0)}[i][j] = \begin{cases}
0, & i = j,\\
w(i, j), & (i, j) \in E,\\
+\infty, & \text{иначе}.
\end{cases}
$$

Переход по вершине $k$:

$$
D^{(k)}[i][j] = \min\bigl(D^{(k-1)}[i][j],\ D^{(k-1)}[i][k] + D^{(k-1)}[k][j]\bigr).
$$

После $k = n$ матрица содержит $\delta(i, j)$ для всех пар. Замена
$D^{(k-1)}[k][j]$ на $D^{(k)}[k][j]$ в переходе не меняет результат (путь через
$k$ не улучшается сам собой), поэтому обновление можно делать на месте — это и
делает библиотека.

Отрицательный цикл проявляется как $D[i][i] < 0$: матрица перестаёт быть
матрицей кратчайших расстояний. Недостижимые пары остаются `infinity`, а не
нулём или мусором; диагональ равна `0` (кроме вершин на отрицательном цикле).

| Вариант | Время | Память | Особенность |
|---|---|---|---|
| `floyd_warshall` | $O(n^3)$ | $O(n^2)$ | последовательный, векторизуемый внутренний цикл |
| `floyd_warshall_parallel(t)` | $O(n^3 / p)$ | $O(n^2)$ | строки независимы внутри шага $k$; `t = 0` — аппаратный параллелизм |
| `floyd_warshall_bitset` | $O(n^3 / 64)$ | $O(n^2 / 64)$ | только достижимость, `DynamicBitset` без лимита в 64 вершины |

<p align="center"><img src="docs/images/floyd_warshall.gif" width="560" alt="Матрица D^(k) по шагам Флойда-Уоршелла"></p>

<p align="center"><img src="docs/images/perf_floyd_warshall.png" width="640" alt="Флойд-Уоршелл: последовательный и параллельный"></p>

```cpp
const std::vector<std::vector<double>> distances = graph.floyd_warshall();
const auto parallel = graph.floyd_warshall_parallel(4);  // 0 — все ядра
const std::vector<routing::DynamicBitset> reach = graph.floyd_warshall_bitset();
```

Демо — матрица $7 \times 7$ с отрицательным ребром: на каждом кадре жёлтым
показаны клетки, улучшенные на шаге $k$, красным — текущая строка и столбец,
тёмным — недостижимые пары. Итоговая матрица сверяется с
`Graph::floyd_warshall`.

## Кэш и инвалидация

`enable_caching(true)` включает кэш расстояний Dijkstra: результат для вершины
$s$ запоминается и возвращается без пересчёта, пока граф не изменился.

Кэш инвалидируется при **любом** изменении графа: `add_vertex`, `add_edge`,
`remove_edge`, `update_edge_weight` и загрузке из файла. Это не эвристика
«сбрасывать иногда», а инвариант: устаревшее расстояние — это тихо неверный
ответ. `clear_cache()` очищает кэш вручную.

```cpp
graph.enable_caching(true);

auto d1 = graph.dijkstra(0);        // считает и кэширует
auto d2 = graph.dijkstra(0);        // из кэша
graph.update_edge_weight(0, 1, 42.0);  // кэш сброшен
auto d3 = graph.dijkstra(0);        // пересчёт
```

Кэш и счётчики профилирования — `mutable`; класс не потокобезопасен.

## Семантика и инварианты

| Правило | Поведение |
|---|---|
| Индексы вершин | `std::size_t`; выход за границы — `std::out_of_range` |
| Веса | только конечные; `NaN`/`Inf` — `std::invalid_argument` |
| `dijkstra`, `a_star` | неотрицательные веса; отрицательное ребро — `std::invalid_argument` |
| `a_star` | эвристика должна возвращать конечное число; иначе `std::invalid_argument` |
| `bellman_ford` | возвращает `{distances, has_negative_cycle}`; при цикле расстояния не кратчайшие |
| `floyd_warshall*` | матрица $n \times n$, диагональ `0`, недостижимые пары — `infinity` |
| Повторный `add_edge` | обновляет вес существующего ребра |
| Кэш | инвалидируется при любом изменении графа |
| Потокобезопасность | нет; чтение и мутации из разных потоков требуют внешней синхронизации |
| Память в профилировании | `memory_delta` — прирост RSS, а не абсолют; `0` на платформах без замера |

`get_current_memory_usage()` на Linux читает `/proc/self/statm`, на Windows
использует `GetProcessMemoryInfo`, на прочих платформах возвращает `0` —
это «замер недоступен», а не «память не используется».

## CLI

`graphbase` — тонкая обёртка над библиотекой: граф из JSON или DOT, результат
алгоритма в JSON. Интеграция из любого языка — `subprocess` плюс `json.loads`,
без биндингов.

```bash
./build/bin/graphbase dijkstra --graph map.json --from 0 --to 4
./build/bin/graphbase bellman-ford --graph rates.json --from 0
./build/bin/graphbase floyd-warshall --graph map.dot --from 3
./build/bin/graphbase info --graph map.dot
```

Пример вывода:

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

- Вход: `.json` (массив рёбер `{from, to, weight}` или `{"edges": [...]}`) либо
  `.dot`/`.gv` (подмножество Graphviz, только `digraph`).
- Недостижимые вершины — `null`: `Infinity` не является валидным JSON.
- Путь возвращает только `dijkstra --to`; при отрицательных весах библиотека
  путь не обещает.
- Коды возврата: `0` — успех, `1` — аргументы, `2` — входные данные, `3` — I/O.

Python-обёртка без биндингов — `integrations/python/graphbase_cli.py`
(только стандартная библиотека):

```python
from graphbase_cli import GraphBase

cli = GraphBase()  # build/bin/graphbase, $GRAPHBASE_BIN или явный путь
result = cli.dijkstra([(0, 1, 2.5), (1, 2, 1.0)], source=0, target=2)
print(result["distances"], result["path"])  # [0.0, 2.5, 3.5] [0, 1, 2]
```

## Интеграция

**CMake-пакет** (`find_package` + `GraphBaseTool::GraphBaseTool`, без
`add_subdirectory`):

```cmake
find_package(GraphBaseTool CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE GraphBaseTool::GraphBaseTool)
```

**C++-пример** `integrations/cpp` — отдельный проект-потребитель: улицы из DOT,
координаты из CSV, порядок объезда по Dijkstra, плечи через A\* с эвристикой из
данных и пересчёт после `update_edge_weight` с проверкой инвалидации кэша.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j"$(nproc)"
cmake -S integrations/cpp -B build-cpp -DCMAKE_PREFIX_PATH="$PWD/build"
cmake --build build-cpp -j"$(nproc)"
./build-cpp/delivery_router integrations/cpp/data/city.dot \
    integrations/cpp/data/city_coords.csv 0 4 7 11
```

Подробности — в [`integrations/cpp/README.md`](integrations/cpp/README.md) и
[`integrations/python/README.md`](integrations/python/README.md).

## Производительность

Все цифры ниже — медиана 7 прогонов `performance_test` на стенде:

| Параметр | Значение |
|---|---|
| CPU | Intel Core i5-8400 @ 2.80 ГГц |
| ОС | Linux 6.12, Debian 13 |
| Компилятор | GCC 14.2, `-O3` |
| OpenMP | включён, 4 потока у `floyd_warshall_parallel` |
| Датасет | детерминированный, seed `20261203`, рёбра $2n$ |
| Прогонов на точку | 7 |

| Операция | $n = 1000$, $m = 2000$ | Сложность | Память |
|---|---:|---|---|
| `dijkstra` | 0.066 мс | $O((n+m)\log n)$ | $O(n + m)$ |
| `a_star` (нулевая $h$) | 0.014 мс | $O((n+m)\log n)$ | $O(n + m)$ |
| `bellman_ford` | 0.112 мс | $O(n \cdot m)$ | $O(n)$ |
| `floyd_warshall` | 113.9 мс | $O(n^3)$ | $O(n^2)$ |
| `floyd_warshall_parallel` | 33.4 мс | $O(n^3 / p)$ | $O(n^2)$ |
| `negative_cycle` | 0.017 мс | $O(n \cdot m)$ | $O(n)$ |

<p align="center"><img src="docs/images/perf_overview.png" width="760" alt="Все основные операции"></p>

График — отдельный прогон тех же медиан, поэтому его точки могут отличаться от
таблицы в пределах разброса.

**Как читать.** Логарифмические оси, поэтому степенной рост выглядит прямой.
Dijkstra, A\* и Bellman-Ford на разреженном графе $m = 2n$ укладываются в
доли миллисекунды; Флойд-Уоршелл кубичен и на $n = 1000$ стоит около 0.1 с,
параллельная версия — около 0.03 с на 4 потоках.

**Оговорки, без которых цифры было бы нечестно сравнивать:**

- это один стенд и один компилятор; на другом железе абсолютные значения
  будут другими;
- точка — один вызов алгоритма с накладными `profile_operation` (чтение
  `/proc/self/statm`), поэтому для очень быстрых операций это заметная доля;
- разброс между прогонами заметный (в отдельных точках до ~30%);
  `*_optimized` в отчёте — псевдонимы `dijkstra`/`a_star`, а не отдельные
  реализации;
- сравнение с Boost.Graph, `networkx` и `python-igraph` — в
  [`docs/COMPARISON.md`](docs/COMPARISON.md), и оно получено другим прогоном,
  поэтому числа между документами сравнивать нельзя.

Воспроизвести:

```bash
python3 scripts/make_perf_report.py --runs 7    # docs/PERFORMANCE.md
.venv/bin/python scripts/make_plots.py --runs 7 # графики в docs/images/
python3 scripts/check_baseline.py               # «стало ли хуже»
```

## Тесты и CI

```bash
ctest --test-dir build --output-on-failure
./build/bin/graph_test
./build/bin/performance_test
```

`ctest` регистрирует 10 проверок: `graph_test` (59 кейсов Catch2: граф + DOT),
`cli_test` (11 кейсов), Python-обёртку CLI, бенчмарк и пять примеров.
Плюс `cpp_integration_test` — сборка примера-потребителя через `find_package` и
проверка A\* против Dijkstra и инвалидации кэша.

Покрыты границы: пустой граф, одна вершина, петля, кратные рёбра,
недостижимые пары, отрицательный цикл, параллельный Флойд на большом $n$,
загрузчики CSV/JSON/DOT.

CI — GitHub Actions: Linux (GCC, C++20), Windows (MSVC), отдельный job
`ASan + UBSan`, проверка схемы benchmark-JSON, `cmake --install` и сборка
C++-примера по установленному пакету.

## Структура проекта

```text
GraphBaseTool/
├── include/GraphBaseTool/graph.hpp   # единственный публичный заголовок
├── src/graph.cpp                     # реализация
├── cli/                              # CLI graphbase
├── tests/                            # Catch2: graph, dot, cli
├── examples/
│   ├── road_routing.cpp
│   ├── negative_weights.cpp
│   ├── grid_astar.cpp
│   ├── dijkstra_trace.cpp            # SVG-кадры Дейкстры
│   ├── trace_algorithms.cpp          # SVG-кадры A*, BF, FW
│   └── svg_canvas.hpp                # общий headless-SVG
├── integrations/{cpp,python}/
├── benchmarks/                       # JSON-схема, сравнение с Boost/networkx/igraph
├── scripts/
│   ├── render_demo.py                # SVG -> GIF
│   ├── make_plots.py                 # PNG-графики
│   ├── make_perf_report.py
│   └── check_baseline.py
├── docs/
│   ├── ARCHITECTURE_AND_API.md
│   ├── PERFORMANCE.md
│   ├── COMPARISON.md
│   ├── ROADMAP.md
│   └── images/                       # GIF и PNG из этого README
└── CMakeLists.txt
```

## Документация

- Архитектура и API: [`docs/ARCHITECTURE_AND_API.md`](docs/ARCHITECTURE_AND_API.md)
- Производительность и baseline: [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md)
- Сравнение с другими библиотеками: [`docs/COMPARISON.md`](docs/COMPARISON.md)
- План развития: [`docs/ROADMAP.md`](docs/ROADMAP.md)
- История версий: [`CHANGELOG.md`](CHANGELOG.md)

## Лицензия

MIT — см. [`LICENSE`](LICENSE).
