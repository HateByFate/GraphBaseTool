#!/usr/bin/env python3
"""docs/PERFORMANCE.md из реального прогона performance_test.

Запускает бенчмарк N раз и для каждой пары (операция, размер) берёт медиану.
Стенд и оговорки фиксируются в самом отчёте: никаких цифр «из воздуха» и
никаких сравнений, которых не было в прогоне.

Пример:
    python3 scripts/make_perf_report.py --runs 7
"""
from __future__ import annotations

import argparse
import json
import statistics
import sys
from datetime import date
from pathlib import Path

# Общие хелперы и схема строк бенчмарка: один источник и для отчёта, и для
# сравнения с baseline (scripts/check_baseline.py).
sys.path.insert(0, str(Path(__file__).resolve().parent))
from perf_common import (  # noqa: E402
    BINARY_NAME,
    DEFAULT_NOISY_BELOW_MS,
    DEFAULT_NOISY_THRESHOLD,
    DEFAULT_RUNS,
    DEFAULT_THRESHOLD,
    OPERATION_ORDER,
    BenchmarkError,
    build_baseline,
    collect_runs,
    find_binary,
    stand_info,
    write_baseline,
    write_text_atomic,
)


def format_ms(value: float) -> str:
    return f"{value:.3f}" if value < 10 else f"{value:.1f}"


def render_report(samples: dict[tuple[str, int], dict], runs: int, root: Path) -> str:
    stand = stand_info(root, samples)
    seed = stand["seed"] if stand["seed"] is not None else "—"
    threads = stand["threads"]
    has_aliases = any(entry["alias_of"] for entry in samples.values())

    lines = [
        "# Производительность",
        "",
        f"Отчёт собран {date.today().isoformat()} из текущего рабочего дерева.",
        "",
        "Цифры — медиана по нескольким прогонам на одной машине. Это не сравнение",
        "с другими библиотеками и не гарантия на вашем железе: результат зависит от",
        "CPU, компилятора, флагов сборки и загрузки системы. Датасет детерминирован",
        f"seed'ом `{seed}` (в пределах одного тулчейна: `std::shuffle` и распределения",
        "не обязаны совпадать между реализациями стандартной библиотеки), поэтому",
        "прогоны сравнимы между собой. Сравнение с Boost.Graph, `networkx` и",
        "`igraph` — в `docs/COMPARISON.md`.",
        "",
        "## Стенд",
        "",
        "| Параметр | Значение |",
        "|---|---|",
        f"| CPU | {stand['cpu']} |",
        f"| ОС | {stand['os']} |",
        f"| Компилятор | {stand['compiler']} |",
        f"| Сборка | {stand['build']} |",
        f"| OpenMP | {stand['openmp']} |",
        f"| Seed датасета | {seed} |",
        f"| Потоки floyd_warshall_parallel | {', '.join(str(t) for t in threads) or '—'} |",
        f"| Прогонов на точку | {runs} |",
        "",
        "## Результаты",
        "",
        "`time_ms` — медиана времени операции (без учёта запуска процесса).",
        "",
        "| Операция | Вершин | Рёбер | Медиана, мс | Мин, мс | Макс, мс |",
        "|---|---:|---:|---:|---:|---:|",
    ]

    known = [op for op in OPERATION_ORDER if any(op == key[0] for key in samples)]
    unknown = sorted({key[0] for key in samples} - set(known))
    for operation in known + unknown:
        keys = sorted(key for key in samples if key[0] == operation)
        for _, size in keys:
            entry = samples[(operation, size)]
            times = entry["times"]
            mark = " †" if entry["alias_of"] else ""
            lines.append(
                f"| `{operation}`{mark} | {size} "
                f"| {entry['edges'] if entry['edges'] is not None else '—'} "
                f"| {format_ms(statistics.median(times))} "
                f"| {format_ms(min(times))} | {format_ms(max(times))} |")

    if has_aliases:
        lines += [
            "",
            "† `*_optimized` — inline-переадресация на `dijkstra`/`a_star`",
            "(отдельной реализации нет), поэтому их строки показывают только шум,",
            "а не ускорение.",
        ]

    lines += [
        "",
        "## Как воспроизвести",
        "",
        "```sh",
        "cmake -S . -B build -DCMAKE_BUILD_TYPE=Release",
        "cmake --build build -j\"$(nproc)\"",
        "python3 scripts/make_perf_report.py --runs 7",
        "```",
        "",
        "Датасет задаётся `GRAPHBASE_BENCH_SEED` (по умолчанию — фиксированное",
        "значение, оно печатается в каждой JSON-строке бенчмарка).",
        "",
        "## Baseline и правило обновления",
        "",
        "`benchmarks/baseline.json` — медианы этого отчёта на стенде выше, точка",
        "отсчёта для вопроса «стало ли хуже»:",
        "",
        "```sh",
        "python3 scripts/check_baseline.py",
        "```",
        "",
        "Скрипт прогоняет `performance_test` N раз, берёт медианы и сравнивает с",
        f"baseline. Порог регрессии — ×{DEFAULT_THRESHOLD:g} (для точек дешевле",
        f"{DEFAULT_NOISY_BELOW_MS:g} мс — ×{DEFAULT_NOISY_THRESHOLD:g}, там фиксированные",
        "накладные `profile_operation` сравнимы с самой операцией). Другой seed —",
        "ошибка (датасеты разные), другой CPU/компилятор/флаги — предупреждение:",
        "числа сравнимы только в пределах одного стенда.",
        "",
        "Baseline обновляется только когда старые числа перестали быть сравнимой",
        "точкой отсчёта:",
        "",
        "- изменился алгоритм или его сложность — осознанно, а не «чтобы позеленело»;",
        "- изменился стенд: CPU, ОС, компилятор, флаги сборки, OpenMP;",
        "- изменился датасет: seed или генератор рёбер.",
        "",
        "Не обновляется, чтобы погасить регрессию: сначала выясняется причина, потом",
        "либо чинится код, либо baseline осознанно сдвигается. Отчёт и baseline",
        "пишутся одной командой — из одного прогона, чтобы цифры совпадали:",
        "",
        "```sh",
        "python3 scripts/make_perf_report.py --runs 7 --write-baseline --note \"причина\"",
        "```",
        "",
        "Проверка baseline не входит в CI: раннеры GitHub — другой стенд, сравнение",
        "давало бы ложные регрессии. Это локальный инструмент перед релизом и после",
        "изменений в горячем пути.",
        "",
        "## Оговорки",
        "",
        "- Каждая точка — один вызов операции, поэтому шум заметен; медиана по",
        "  нескольким прогонам его сглаживает, но не убирает.",
        "- Время включает накладные расходы `profile_operation`: он дважды читает",
        "  `/proc/self/statm` (`get_current_memory_usage`) на точку. Для операций",
        "  короче ~0.1 мс эти накладные расходы сопоставимы с самой операцией.",
        "- Эвристика `a_star` в бенчмарке нулевая (`return 0.0`), поэтому это тот же",
        "  Дейкстра с дополнительной работой, а не ускорение.",
        "- `graph_creation` меряет только `add_vertex`/`add_edge` по заранее",
        "  подготовленному списку рёбер; генерация датасета (`shuffle`, веса) в",
        "  замер не входит.",
        "- `floyd_warshall_parallel` запускается с фиксированным числом потоков",
        "  (`kParallelThreads` в `benchmarks/performance_test.cpp`). На графах",
        "  меньше 256 вершин он уходит в последовательный проход",
        "  (`kParallelThreshold` в `src/graph.cpp`), поэтому точки 100/200 —",
        "  фактически тот же `floyd_warshall`, а не ускорение.",
        "- Датасеты синтетические (`prepare_edges`, рёбра = 2×вершин), а не",
        "  реальные дорожные графы.",
        "- `dijkstra` использует индексированную кучу с decrease-key: очередь",
        "  занимает O(V), а не O(E), как было бы при ленивом удалении дубликатов.",
        "- Внутренний цикл `floyd_warshall` без ветвлений и векторизуется, поэтому",
        "  время не зависит от плотности графа и от числа недостижимых пар.",
        "- `floyd_warshall` — O(N³) по времени и O(N²) по памяти; на 1000 вершин",
        "  это уже сотни миллисекунд, что видно в таблице.",
    ]
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Собрать docs/PERFORMANCE.md и benchmarks/baseline.json из реального прогона")
    parser.add_argument("--binary", help="путь к performance_test (по умолчанию ищем в build/)")
    parser.add_argument("--runs", type=int, default=DEFAULT_RUNS,
                        help=f"сколько раз прогнать бенчмарк (по умолчанию {DEFAULT_RUNS})")
    parser.add_argument("--out", default="docs/PERFORMANCE.md", help="куда записать отчёт")
    parser.add_argument("--write-baseline", action="store_true",
                        help="записать benchmarks/baseline.json из этого же прогона")
    parser.add_argument("--baseline-out", default="benchmarks/baseline.json",
                        help="куда записать baseline (по умолчанию benchmarks/baseline.json)")
    parser.add_argument("--note", default="",
                        help="причина обновления baseline (обязательна с --write-baseline)")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs должен быть >= 1")
    if args.write_baseline and not args.note:
        parser.error("--write-baseline требует --note: причина обновления baseline")

    root = Path(__file__).resolve().parent.parent
    binary = find_binary(root, args.binary)
    if binary is None:
        sys.stderr.write(
            f"не найден {BINARY_NAME}: собери проект (cmake --build build) "
            "или передай --binary\n")
        return 1

    try:
        samples = collect_runs(binary, args.runs)
    except BenchmarkError as exc:
        sys.stderr.write(f"{exc}\n")
        return 1
    if not samples:
        sys.stderr.write("бенчмарк не выдал ни одной JSON-строки\n")
        return 1

    # Смешанный прогон (разные seed/потоки внутри одного отчёта) дал бы
    # таблицу, где шапка описывает не все строки.
    seeds = {entry["seed"] for entry in samples.values() if entry["seed"] is not None}
    threads = {entry["threads"] for entry in samples.values() if entry["threads"] is not None}
    if len(seeds) > 1:
        sys.stderr.write(f"разные seed в одном прогоне: {sorted(seeds)}\n")
        return 1
    if len(threads) > 1:
        sys.stderr.write(f"разное число потоков в одном прогоне: {sorted(threads)}\n")
        return 1

    out_path = Path(args.out)
    if not out_path.is_absolute():
        out_path = root / out_path
    report_text = render_report(samples, args.runs, root)

    baseline_path = None
    baseline_data = None
    if args.write_baseline:
        baseline_path = Path(args.baseline_out)
        if not baseline_path.is_absolute():
            baseline_path = root / baseline_path
        existing = None
        if baseline_path.is_file():
            try:
                existing = json.loads(baseline_path.read_text(encoding="utf-8"))
            except json.JSONDecodeError:
                # Битый baseline не должен молча потерять дату создания:
                # честнее продолжить и перезаписать, но сказать об этом.
                sys.stderr.write(f"{baseline_path}: старый baseline не разбирается, "
                                 "created будет сегодняшним\n")
        baseline_data = build_baseline(samples, stand_info(root, samples), args.runs,
                                       args.note,
                                       existing if isinstance(existing, dict) else None)

    # Baseline пишется первым: пара «отчёт + точка отсчёта» должна быть из одного
    # прогона, а атомарная запись не оставит полуфайл при обрыве.
    if baseline_data is not None:
        write_baseline(baseline_path, baseline_data)
    write_text_atomic(out_path, report_text)
    print(f"точек: {len(samples)}, прогонов: {args.runs}, отчёт: {out_path}")
    if baseline_data is not None:
        print(f"baseline: {len(baseline_data['rows'])} точек, прогонов: {args.runs}, "
              f"файл: {baseline_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
