# Changelog

Формат — [Keep a Changelog](https://keepachangelog.com/ru/1.1.0/),
версионирование — [SemVer](https://semver.org/lang/ru/).

## [2.1.0] - 2026-12-04

### Added

- Headless-демо на каждый алгоритм: `examples/trace_algorithms.cpp` рисует
  пошаговые SVG-кадры A*, Bellman-Ford (раунды релаксации) и Floyd-Warshall
  (матрица `D^(k)`), общий холст — `examples/svg_canvas.hpp`. Итог каждой
  трассировки сверяется с библиотекой, поэтому кадры не расходятся с
  результатом. `scripts/render_demo.py` собирает четыре GIF:
  Dijkstra, A*, Bellman-Ford и Floyd-Warshall.
- `scripts/make_plots.py` — PNG-графики масштабирования по каждому алгоритму
  (log-log, медианы реального прогона `performance_test`, тёмная тема под GIF).
- README переписан: модель графа и обозначения, математика и сложности каждого
  алгоритма, GIF и график под каждым методом, семантика, CLI, интеграции,
  производительность с оговорками. Добавлен полный английский двойник
  `README.en.md` со ссылками-переключателями.

### Changed

- `Graph::dijkstra` использует индексированную кучу с decrease-key вместо
  `std::priority_queue` с ленивым удалением: очередь занимает O(V) вместо O(E)
  (на плотном графе 2000 вершин / 500 000 рёбер дельта RSS 258 → 139 КБ),
  время на 1000/10000 рёбер — 200 → 106 мкс, на 2000/500000 — 911 → 388 мкс.
- Проверка «нет отрицательных весов» больше не сканирует рёбра: число рёбер с
  отрицательным весом ведётся при `add_edge`/`update_edge_weight`/`remove_edge`
  (загрузчики идут через них же), поэтому `dijkstra`/`a_star` проверяют только
  счётчик. Семантика не меняется: отрицательный вес по-прежнему бросает
  `std::invalid_argument`.
- Внутренний цикл `floyd_warshall`/`floyd_warshall_parallel` без ветвлений и
  векторизуется: на 1000 вершинах 289 → 88 мс последовательно и 81 → 22 мс
  параллельно (4 потока).
- Бенчмарки: общий генератор датасета `benchmarks/bench_dataset.hpp` (seed точки
  зависит от seed, вершин и рёбер, а не от порядка прогонов); новый
  `benchmarks/compare_boost.cpp` сравнивает с Boost.Graph на том же датасете,
  что `performance_test`, и сверяет результаты обеих библиотек до замера
  (старый `boost_benchmark` с плотностью 10×N оставлен как исторический).
  Результаты — в `docs/COMPARISON.md`; CI собирает `compare_boost` и проверяет
  его JSON по схеме.

### Added

- C++-пример интеграции `integrations/cpp`: отдельный проект-потребитель
  (`find_package(GraphBaseTool CONFIG REQUIRED)`), который читает улицы из DOT и
  координаты из CSV, строит порядок объезда остановок по Dijkstra, проводит
  плечи A* с эвристикой, выведенной из данных, и пересчитывает маршрут после
  `update_edge_weight` — с проверкой, что кэш сбросился. Собирается в ctest
  (`cpp_integration_test`) по build-tree экспорту, в CI — по установленному
  пакету; inline consumer smoke test этим заменён. Для потребителей без
  `install` добавлен `export(EXPORT GraphBaseToolTargets)` в каталог сборки.
- Python-интеграция без биндингов: `integrations/python/graphbase_cli.py` —
  обёртка над CLI (`subprocess` + `json`, только стандартная библиотека).
  Граф передаётся путём к `.json`/`.dot` или списком рёбер (словари либо тройки
  `from/to/weight`), бинарь ищется по `GRAPHBASE_BIN`, дереву сборки и `PATH`;
  ошибки CLI приходят как `GraphBaseError` с кодом возврата. Тесты
  `integrations/python/test_graphbase_cli.py` без pytest, регистрируются в
  `ctest` как `python_cli_test`, если найден Python 3.
- CLI `graphbase` (`cli/`): граф из JSON или DOT, команды `dijkstra`,
  `bellman-ford`, `floyd-warshall`, `info`, результат в JSON со `schema_version`
  (недостижимые вершины — `null`, а не `Infinity`). Логика вынесена в статическую
  библиотеку `graphbase_cli`, поэтому тесты зовут `run()` напрямую, без процессов.
- `Graph::load_from_dot`: чтение подмножества Graphviz DOT — только `digraph`,
  цепочки `a -> b -> c`, атрибуты `weight` (синоним `label`, как в `to_dot`),
  комментарии `//`, `/* */`, `#`. Имена из одних цифр трактуются как индексы
  вершин, остальные нумеруются по порядку появления; `graph`, `--` и `subgraph` —
  ошибка входных данных, а не молчаливое угадывание.
- Стабильная схема benchmark-JSON: `benchmarks/schema/benchmark_row.schema.json`,
  `schema_version` и `unit` в каждой строке (`performance_test`, `boost_benchmark`,
  networkx/igraph), общие константы в `benchmarks/bench_schema.hpp`/`bench_schema.py`.
  `benchmarks/validate_benchmarks.py` проверяет строки по схеме на stdlib; CI гоняет
  его на реальном выводе `performance_test`, а `run_benchmarks.py` падает с ненулевым
  кодом, если эмиттер разошёлся со схемой, вместо тихого пропуска строк.
- Headless-визуализация: `examples/dijkstra_trace` рисует пошаговые SVG-кадры
  Дейкстры, `scripts/render_demo.py` собирает из них GIF для README. Итоговые
  расстояния сверяются с `Graph::dijkstra`.
- `docs/PERFORMANCE.md` и `scripts/make_perf_report.py`: отчёт собирается из
  реального прогона (медианы, стенд, оговорки), а не пишется руками.
- `benchmarks/baseline.json` и `scripts/check_baseline.py`: сравнение прогона с
  зафиксированными медианами (порог регрессии ×1.25, для точек дешевле 0.1 мс —
  ×1.60). Проверяются seed, число рёбер и стенд: чужой seed — ошибка, другой
  CPU/компилятор или генератор датасета — предупреждение. Коды возврата:
  0 — регрессий нет, 1 — есть, 2 — ошибка ввода или прогона. На Linux
  предупреждает о высокой load average: на загруженной машине параллельные
  замеры шумные. Правило обновления baseline — в `docs/PERFORMANCE.md`.
- `scripts/make_perf_report.py --write-baseline`: отчёт и baseline пишутся из
  одного прогона, поэтому цифры в них совпадают; `created` при обновлении
  сохраняется.
- `scripts/perf_common.py`: общие хелперы прогонов и описания стенда для отчёта
  и проверки baseline (один разбор схемы вместо двух копий).

### Changed

- `docs/ROADMAP.md` переписан: GUI вынесен в явные не-цели, визуализация —
  только headless; Python bindings переведены в условный этап с критериями входа.
- `benchmarks/performance_test.cpp`: детерминированный seed
  (`GRAPHBASE_BENCH_SEED`, по умолчанию `20261203`), `graph_creation` меряет
  только `add_vertex`/`add_edge`, `*_optimized` помечены `alias_of`.
  Мёртвые `measure_time`/`measure_memory_usage` удалены.

### Fixed

- Регрессия `floyd_warshall_parallel` (до ×1.5 на разреженных графах): после
  выноса релаксации в хелпер с диапазоном `[begin, end)` компилятор перестал
  поднимать указатель на строку `dist[i]` из внутреннего цикла. Релаксация
  теперь по одной строке (`floyd_warshall_relax_row`), время вернулось к
  прежнему; baseline поймал это первым прогоном.

## [2.0.0] - 2026-12-03

Переход на C++20 и кроссплатформенная сборка: одна кодовая база для Linux и Windows.

### Added

- C++20-ядро: `namespace routing`, единый публичный заголовок
  `include/GraphBaseTool/graph.hpp`.
- `a_star` с шаблонной эвристикой (`std::invocable<size_t, size_t>`), проверка
  конечности эвристики на старте и при раскрытии вершины.
- `bellman_ford` с корректным флагом отрицательного цикла; расстояния считаются
  в `long double`, чтобы большие по модулю веса не маскировали цикл.
- `has_negative_cycle()` / `get_negative_cycle()` — поиск отрицательного цикла
  в любой компоненте графа.
- `floyd_warshall_parallel` (OpenMP, фолбэк на `std::thread`) и
  `floyd_warshall_bitset` с `DynamicBitset` без ограничения в 64 вершины.
- Валидация входных данных: `std::out_of_range` на неверные индексы,
  `std::invalid_argument` на `NaN`/`Inf`-веса и отрицательные веса в
  `dijkstra`/`a_star`.
- Загрузка CSV/JSON с защитой от абсурдных индексов, экспорт в Graphviz DOT,
  `reserve()`, статистика графа (`get_stats`).
- CMake-пакет: установка, `GraphBaseTool::GraphBaseTool`, `GraphBaseToolConfig.cmake`,
  consumer smoke test в CI.
- Примеры: `road_routing`, `negative_weights`, `grid_astar`.
- Catch2 3-набор тестов с граничными случаями (пустой граф, петли,
  недостижимые пары, отрицательные циклы, параллельный Флойд, загрузчики).
- `GRAPHBASE_ENABLE_SANITIZERS` и CI-job с ASan/UBSan.
- CI на Linux (GCC) и Windows (MSVC): сборка, тесты, smoke-бенчмарк, install.

### Changed

- Минимальные требования: CMake 3.20+, компилятор с C++20 (GCC 11+,
  Clang 14+, MSVC 19.30+).
- Зависимости подтягиваются через `find_package`, затем `FetchContent`
  (`nlohmann_json`, `Catch2`); vcpkg больше не требуется.
- Бенчмарки печатают JSON-строки, `benchmarks/run_benchmarks.py` собирает отчёт
  и графики; сравнение с Boost.Graph, networkx и python-igraph.
- `get_current_memory_usage()` работает на Linux через `/proc/self/statm`
  (на Windows — `GetProcessMemoryInfo`, на прочих платформах возвращает 0).

### Removed

- Устаревший дубль заголовка `src/graph.hpp`.
- Windows-специфичный установщик (`setup.py`, `.bat`/`.ps1`, `vcpkg_installed`).

### Fixed

- Кэш расстояний инвалидируется при `add_vertex`, `add_edge`, `remove_edge`
  и `update_edge_weight`.
- Отрицательные веса не «поддерживаются» молча в `dijkstra`/`a_star`,
  а отклоняются с `std::invalid_argument`.
- Компаратор очереди A* не ломается неконечной эвристикой.
- `floyd_warshall_*` заполняет диагональ нулями, а недостижимые пары —
  `infinity`, без мусора в матрице.

[2.1.0]: https://github.com/HateByFate/GraphBaseTool/compare/v2.0.0...v2.1.0
[2.0.0]: https://github.com/HateByFate/GraphBaseTool/releases/tag/v2.0.0
