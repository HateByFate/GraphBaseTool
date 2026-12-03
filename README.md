# GraphBaseTool

[![CI](https://github.com/HateByFate/GraphBaseTool/actions/workflows/ci.yml/badge.svg)](https://github.com/HateByFate/GraphBaseTool/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

`GraphBaseTool` — C++20-библиотека для взвешенных графов: базовые операции,
кратчайшие пути, кэширование, статистика и профилирование.

Подходит для учебных задач, прототипов и инженерных сценариев (routing,
анализ сетей, game AI).

## Возможности

- Управление графом: добавление/удаление рёбер, обновление весов, проверка связей.
- Алгоритмы: `dijkstra`, `a_star` (шаблонная эвристика), `bellman_ford`,
  `floyd_warshall`, `floyd_warshall_parallel`, `floyd_warshall_bitset`.
- Поиск отрицательных циклов в любой компоненте графа.
- Загрузка из CSV/JSON и экспорт в Graphviz DOT.
- CLI `graphbase`: граф из JSON/DOT, расстояния и путь в JSON — интеграция из
  любого языка без биндингов.
- Кэш расстояний с автоматической инвалидацией при любом изменении графа.
- Статистика графа и профилирование операций.
- Кроссплатформенность: Linux и Windows.

## Демо

Headless-визуализация Дейкстры на сетке 12×8: зелёные — зафиксированные вершины,
жёлтые — фронт поиска, красный контур — текущая вершина, яркая линия — найденный
кратчайший путь. Кадры рисует пример `examples/dijkstra_trace.cpp`: обход для
анимации считается пошагово, но итоговые расстояния и сам маршрут сверяются с
`Graph::dijkstra`, поэтому картинка не может разойтись с библиотекой. GIF
воспроизводим:

```bash
python3 scripts/render_demo.py
```

![Трассировка Дейкстры](docs/images/dijkstra_grid.gif)

## Требования

- Компилятор с C++20 (GCC 11+, Clang 14+, MSVC 19.30+).
- CMake 3.20+.
- `nlohmann_json` — обязательна для сборки библиотеки.
- `Catch2` 3.x — только для тестов.
- OpenMP — опционально, ускоряет `floyd_warshall_parallel`.

Если зависимость не найдена в системе, CMake скачает её через `FetchContent`.

## Сборка

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

Windows (MSVC):

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Полезные опции CMake:

- `-DGRAPHBASE_BUILD_TESTS=OFF` — без тестов;
- `-DGRAPHBASE_BUILD_BENCHMARKS=OFF` — без бенчмарков;
- `-DGRAPHBASE_BUILD_EXAMPLES=OFF` — без примеров;
- `-DGRAPHBASE_BUILD_CLI=OFF` — без CLI `graphbase`;
- `-DGRAPHBASE_ENABLE_NATIVE=ON` — `-march=native` (бинарь будет непереносимым);
- `-DGRAPHBASE_USE_OPENMP=OFF` — отключить OpenMP.
- `-DGRAPHBASE_ENABLE_SANITIZERS=ON` — сборка с ASan+UBSan (GCC/Clang, не MSVC).

## Пример

```cpp
#include <GraphBaseTool/graph.hpp>
#include <iostream>

int main() {
    routing::Graph graph;

    const std::size_t v0 = graph.add_vertex();
    const std::size_t v1 = graph.add_vertex();
    const std::size_t v2 = graph.add_vertex();

    graph.add_edge({v0, v1, 3.0});
    graph.add_edge({v1, v2, 2.0});
    graph.add_edge({v0, v2, 10.0});

    const auto distances = graph.dijkstra(v0);
    std::cout << "Distance v0 -> v2: " << distances[v2] << '\n';
    // 5
}
```

## Примеры

Готовые сценарии из `examples/` (собираются по умолчанию, каждый прогоняется в `ctest`):

| Пример | Что показывает |
| --- | --- |
| `road_routing` | Dijkstra на дорожном графе, восстановление маршрута и недостижимые вершины |
| `negative_weights` | Bellman-Ford на графе обменных курсов, поиск арбитражного цикла |
| `grid_astar` | A* с манхэттенской эвристикой на сетке с препятствиями |
| `dijkstra_trace` | Пошаговая трассировка Дейкстры → SVG-кадры для headless-визуализации |

```bash
./build/bin/road_routing
./build/bin/negative_weights
./build/bin/grid_astar
./build/bin/dijkstra_trace /tmp/graphbase-frames
```

При multi-config сборке (MSVC) исполняемые файлы лежат в `build/bin/Release/`
и имеют расширение `.exe`, например `build\bin\Release\grid_astar.exe`.

### Интеграция в C++-приложение

`integrations/cpp` — отдельный проект-потребитель: `find_package(GraphBaseTool
CONFIG REQUIRED)` плюс `GraphBaseTool::GraphBaseTool`, без `add_subdirectory`.
Диспетчер доставки читает улицы из DOT и координаты из CSV, строит порядок
объезда по Dijkstra, проводит плечи через A* и пересчитывает маршрут после
изменения веса ребра (кэш инвалидируется).

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j"$(nproc)"
cmake -S integrations/cpp -B build-cpp -DCMAKE_PREFIX_PATH="$PWD/build"
cmake --build build-cpp -j"$(nproc)"
./build-cpp/delivery_router integrations/cpp/data/city.dot \
    integrations/cpp/data/city_coords.csv 0 4 7 11
```

Подробности и JSON-отчёт — в `integrations/cpp/README.md`.

## CLI

`graphbase` — тонкая обёртка над библиотекой: читает граф, печатает результат
алгоритма в JSON. Интеграция из любого языка без биндингов — `subprocess` плюс
`json.loads`.

```bash
./build/bin/graphbase dijkstra --graph road.json --from 0 --to 7
./build/bin/graphbase bellman-ford --graph rates.json --from 0
./build/bin/graphbase floyd-warshall --graph map.dot --from 3
./build/bin/graphbase info --graph map.dot
```

- Вход: `.json` (массив рёбер или `{"edges": [...]}`, формат
  `Graph::load_from_json`) либо `.dot`/`.gv` (подмножество Graphviz, только
  `digraph` — см. `Graph::load_from_dot`).
- Выход: JSON со `schema_version`, `algorithm`, `graph`, `distances`, `path`,
  `path_weight`, `has_negative_cycle`. Недостижимые вершины — `null`:
  `Infinity` в JSON недопустим.
- Путь отдаёт `dijkstra --to`; `bellman-ford` и `floyd-warshall` путь не
  возвращают (при отрицательных весах библиотека его не обещает).
- Коды возврата: `0` — успех, `1` — ошибка аргументов, `2` — ошибка входных
  данных, `3` — ошибка ввода-вывода. Полная справка — `graphbase --help`.

Готовая обёртка для Python — `integrations/python/graphbase_cli.py` (только
стандартная библиотека, без биндингов; подробности в
`integrations/python/README.md`):

```python
from graphbase_cli import GraphBase

cli = GraphBase()  # build/bin/graphbase, $GRAPHBASE_BIN или явный путь
result = cli.dijkstra([(0, 1, 2.5), (1, 2, 1.0)], source=0, target=2)
print(result["distances"], result["path"])  # [0.0, 2.5, 3.5] [0, 1, 2]
```

Тесты обёртки: `python3 -m unittest discover -s integrations/python`. Они же
регистрируются в `ctest` как `python_cli_test`, если найден Python 3.

## Семантика и инварианты

- Индексы вершин — `std::size_t`; выход за границы бросает `std::out_of_range`.
- Веса рёбер должны быть конечными; `NaN`/`Inf` отклоняются `std::invalid_argument`.
- `dijkstra` и `a_star` требуют неотрицательных весов и бросают
  `std::invalid_argument` при отрицательном ребре.
- `a_star` использует эвристику вызывающего кода; если она вернёт `NaN`/`Inf`,
  бросается `std::invalid_argument`. При несогласованной эвристике путь может
  быть неоптимальным (но это не UB).
- `bellman_ford` возвращает `{distances, has_negative_cycle}`; при отрицательном
  цикле расстояния не являются кратчайшими путями.
- `floyd_warshall*` возвращает матрицу `N×N`: диагональ `0` (кроме вершин на
  отрицательном цикле), недостижимые пары — `infinity`. `floyd_warshall_bitset`
  возвращает матрицу достижимости без ограничения в 64 вершины.
- Повторный `add_edge(from, to, w)` обновляет вес существующего ребра.
- Кэш (`enable_caching(true)`) инвалидируется при `add_vertex`, `add_edge`,
  `remove_edge`, `update_edge_weight`.
- `profile_operation` пишет в `ProfilingResult::memory_delta` прирост RSS за
  операцию; `PerformanceStats::peak_memory_delta` — максимум такого прироста.
  Абсолютный RSS процесса даёт `get_current_memory_usage()` (`0`, если замер
  недоступен на платформе).
- Класс не потокобезопасен: мутации и чтение из разных потоков требуют внешней
  синхронизации.

## Тесты и бенчмарки

```bash
./build/bin/graph_test
ctest --test-dir build --output-on-failure
./build/bin/performance_test
```

`ctest` запускает и бенчмарк (`performance_test`) с меткой `benchmark`.

Полный прогон с отчётом и сравнением с другими библиотеками (Linux/Windows):

```bash
python3 benchmarks/run_benchmarks.py                 # всё, что установлено
python3 benchmarks/run_benchmarks.py --skip-external  # только C++
```

Проверка «стало ли хуже» относительно зафиксированного замера на этом стенде:

```bash
python3 scripts/check_baseline.py          # сравнить с benchmarks/baseline.json
```

Правило обновления baseline — в `docs/PERFORMANCE.md`.

Подробности — в `benchmarks/README.md`.

## Документация

- Архитектура и API: `docs/ARCHITECTURE_AND_API.md`
- План развития: `docs/ROADMAP.md`
- Производительность стенда: `docs/PERFORMANCE.md`
- Сравнение с Boost.Graph, `networkx` и `igraph`: `docs/COMPARISON.md`
- История версий: `CHANGELOG.md`

## Структура проекта

```text
GraphBaseTool/
├── include/GraphBaseTool/graph.hpp
├── src/graph.cpp
├── cli/
├── tests/graph_test.cpp
├── tests/dot_test.cpp
├── tests/cli_test.cpp
├── examples/
├── integrations/
│   ├── cpp/
│   └── python/
├── benchmarks/
├── scripts/
├── docs/
│   ├── ARCHITECTURE_AND_API.md
│   ├── ROADMAP.md
│   ├── PERFORMANCE.md
│   ├── COMPARISON.md
│   └── images/dijkstra_grid.gif
├── .github/workflows/ci.yml
├── CMakeLists.txt
├── CHANGELOG.md
└── LICENSE
```

## Лицензия

MIT — полный текст в `LICENSE`.
