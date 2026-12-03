# Бенчмарки GraphBaseTool

Набор для воспроизводимых замеров и сравнения с другими библиотеками.

## Что здесь есть

| Файл | Что делает | Зависимости |
|---|---|---|
| `performance_test.cpp` | Замеры самого `GraphBaseTool` (Dijkstra, A*, Bellman-Ford, Floyd, parallel, кэш) | только библиотека |
| `boost_benchmark.cpp` | Сравнение с Boost.Graph (Dijkstra/Floyd/A*) | Boost Graph headers (опционально) |
| `networkx_benchmark.py` | Сравнение с `networkx` | `networkx`, `psutil` (опционально) |
| `igraph_benchmark.py` | Сравнение с `python-igraph` | `igraph`, `psutil` (опционально) |
| `run_benchmarks.py` | Оркестратор: запускает всё, собирает JSON, пишет отчёт и графики | stdlib; `matplotlib` для графиков |
| `bench_schema.py` | Общие поля строки и проверка по схеме | stdlib |
| `schema/benchmark_row.schema.json` | Канонический формат строки benchmark-JSON | — |
| `validate_benchmarks.py` | Проверка JSONL/JSON-файла по схеме (в CI и вручную) | stdlib |

Все бенчмарки печатают JSON Lines по одной схеме:
`benchmarks/schema/benchmark_row.schema.json` (обязательные поля
`schema_version`, `unit`, `library`, `operation`, `size`, `edges`, `time_ms`).

```json
{"schema_version":1,"unit":"ms","library":"GraphBaseTool","operation":"dijkstra","size":100,"edges":200,"time_ms":0.018,"memory_mb":0.0,"seed":20261203}
```

`schema_version` меняется только при несовместимой правке полей; новые
необязательные поля версию не поднимают. Правило записано в
`benchmarks/bench_schema.py`, там же проверка строк на stdlib (без `jsonschema`).

Проверить формат можно до агрегации — и вручную, и в CI:

```sh
./build/bin/performance_test | python3 benchmarks/validate_benchmarks.py -
python3 benchmarks/validate_benchmarks.py results/benchmark_results.json
```

Код возврата 1 — нарушение схемы или пустой ввод. `run_benchmarks.py` проверяет
каждую строку до агрегации и при любом нарушении завершается с кодом 1, не записывая
`benchmark_results.*`: неполный отчёт не должен выглядеть как полный. Ошибки разбора и
схемы печатаются с указанием «файл:строка». `scripts/make_perf_report.py` проверяет
`performance_test` по этой же схеме.

Датасет детерминирован: `performance_test` берёт seed из `GRAPHBASE_BENCH_SEED`
(по умолчанию `20261203`) и печатает его в каждой строке. `graph_creation`
меряет только `add_vertex`/`add_edge` — генерация рёбер в замер не входит.

`run_benchmarks.py` парсит их и агрегирует.

## Сборка

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

Бинарники появятся в `build/bin/`:
- `build/bin/performance_test`
- `build/bin/boost_benchmark` (если найден Boost Graph)

## Запуск

Только свой бенчмарк (быстро, без внешних зависимостей):

```sh
./build/bin/performance_test
```

Полный прогон + отчёт + графики:

```sh
python3 benchmarks/run_benchmarks.py
```

Полезные флаги:

```sh
# без внешних Python-библиотек (только C++)
python3 benchmarks/run_benchmarks.py --skip-external

# без графиков (нужен только stdlib)
python3 benchmarks/run_benchmarks.py --no-plots

# свой каталог результатов
python3 benchmarks/run_benchmarks.py --out-dir results
```

Результаты по умолчанию пишутся в `results/`:
- `benchmark_results.json` — сырые строки;
- `benchmark_results.md` — таблицы;
- `benchmark_time_ms.png`, `benchmark_memory_mb.png` — графики (если есть matplotlib).

## Опциональные зависимости

```sh
python3 -m pip install -r benchmarks/requirements.txt
```

`requirements.txt` — только для Python-сравнений и графиков. C++-бенчмарки
работают без них. Если библиотеки не установлены, соответствующий скрипт
пропускается с предупреждением, а не роняет прогон.

## Память

`memory_mb` в C++-бенчмарках — **дельта RSS** во время операции (минимум 0),
а не абсолютное потребление. На Linux читается `/proc/self/statm`, на Windows —
`GetProcessMemoryInfo`. Абсолютный RSS даёт `Graph::get_current_memory_usage()`.
