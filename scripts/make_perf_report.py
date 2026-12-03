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
import platform
import statistics
import subprocess
import sys
from datetime import date
from pathlib import Path

# Схема строк бенчмарка живёт в benchmarks/: отчёт не должен молча принимать
# строки, которые CI считает невалидными.
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "benchmarks"))
from bench_schema import load_schema, validate_row  # noqa: E402

BINARY_NAME = "performance_test"

# Порядок операций в отчёте: от дешёвых к самым дорогим.
OPERATION_ORDER = [
    "graph_creation",
    "dijkstra",
    "dijkstra_optimized",
    "a_star",
    "a_star_optimized",
    "bellman_ford",
    "negative_cycle",
    "floyd_warshall",
    "floyd_warshall_parallel",
]


def find_binary(root: Path, explicit: str | None) -> Path | None:
    if explicit:
        path = Path(explicit)
        return path if path.is_file() else None
    candidates = []
    for folder in ("build/bin", "build/bin/Release", "build/Release", "build"):
        candidates.append(root / folder / BINARY_NAME)
        candidates.append(root / folder / (BINARY_NAME + ".exe"))
    for path in candidates:
        if path.is_file():
            return path
    return None


def cpu_model() -> str:
    cpuinfo = Path("/proc/cpuinfo")
    if cpuinfo.is_file():
        for line in cpuinfo.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.lower().startswith("model name"):
                return line.split(":", 1)[1].strip()
    return platform.processor() or "неизвестно"


def compiler_line(root: Path) -> str:
    for key in ("CMAKE_CXX_COMPILER:FILEPATH", "CMAKE_CXX_COMPILER:STRING"):
        value = cmake_cache_value(root, key)
        if value:
            candidate = value
            break
    else:
        candidate = "c++"
    for executable in (candidate, "c++", "g++"):
        try:
            result = subprocess.run([executable, "--version"], capture_output=True,
                                    text=True, check=False)
        except OSError:
            continue
        if result.returncode == 0 and result.stdout:
            return result.stdout.splitlines()[0].strip()
    return "неизвестно"


def cmake_cache_value(root: Path, key: str) -> str | None:
    cache = root / "build" / "CMakeCache.txt"
    if not cache.is_file():
        return None
    # Строки кэша выглядят как KEY:TYPE=VALUE.
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("//") or "=" not in line:
            continue
        name, value = line.split("=", 1)
        if name.split(":", 1)[0] == key:
            return value
    return None


def collect_runs(binary: Path, runs: int) -> dict[tuple[str, int], dict]:
    samples: dict[tuple[str, int], dict] = {}
    schema = load_schema()
    for _ in range(runs):
        result = subprocess.run(
            [str(binary)], capture_output=True, text=True, encoding="utf-8", check=False
        )
        if result.returncode != 0:
            sys.stderr.write(result.stderr)
            raise SystemExit(f"{binary} завершился с кодом {result.returncode}")
        for lineno, line in enumerate(result.stdout.splitlines(), 1):
            line = line.strip()
            if not line:
                continue
            # Любая непустая не-JSON строка — расхождение с CI: молча
            # пропустив её, отчёт принял бы неполный прогон за полный.
            if not line.startswith("{"):
                sys.stderr.write(f"[schema] {binary.name}:{lineno}: не JSON-строка: {line[:100]}\n")
                raise SystemExit(f"строка {lineno} не является JSON-строкой бенчмарка")
            try:
                row = json.loads(line)
            except json.JSONDecodeError as exc:
                sys.stderr.write(f"[schema] {binary.name}:{lineno}: не JSON: {exc}\n")
                raise SystemExit(f"строка {lineno} не разбирается как JSON") from None
            problems = validate_row(row, schema, f"{binary.name}:{lineno}")
            if problems:
                sys.stderr.write("\n".join(f"[schema] {p}" for p in problems) + "\n")
                raise SystemExit(f"строка {lineno} не соответствует схеме бенчмарка")
            key = (str(row["operation"]), int(row["size"]))
            entry = samples.setdefault(key, {"edges": row.get("edges"), "times": [],
                                             "seed": row.get("seed"),
                                             "threads": row.get("threads"),
                                             "alias_of": row.get("alias_of")})
            entry["times"].append(float(row["time_ms"]))
            if entry["edges"] is None:
                entry["edges"] = row.get("edges")
            for field in ("seed", "threads", "alias_of"):
                if entry[field] is None:
                    entry[field] = row.get(field)
    return samples


def format_ms(value: float) -> str:
    return f"{value:.3f}" if value < 10 else f"{value:.1f}"


def openmp_state(root: Path) -> str:
    enabled = cmake_cache_value(root, "GRAPHBASE_USE_OPENMP")
    flags = cmake_cache_value(root, "OpenMP_CXX_FLAGS")
    if enabled == "ON":
        return f"включена ({flags})" if flags else "ON, но OpenMP не найден"
    if enabled == "OFF":
        return "выключена"
    return "неизвестно"


def render_report(samples: dict[tuple[str, int], dict], runs: int, root: Path) -> str:
    seed = next((entry["seed"] for entry in samples.values() if entry["seed"] is not None), "—")
    threads = sorted({entry["threads"] for entry in samples.values()
                      if entry["threads"] is not None})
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
        "прогоны сравнимы между собой.",
        "",
        "## Стенд",
        "",
        "| Параметр | Значение |",
        "|---|---|",
        f"| CPU | {cpu_model()} |",
        f"| ОС | {platform.system()} {platform.release()} |",
        f"| Компилятор | {compiler_line(root)} |",
        f"| Сборка | {cmake_cache_value(root, 'CMAKE_BUILD_TYPE') or 'неизвестно'} |",
        f"| OpenMP | {openmp_state(root)} |",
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
        "  (`kParallelThreads` в `benchmarks/performance_test.cpp`).",
        "- Датасеты синтетические (`prepare_edges`, рёбра = 2×вершин), а не",
        "  реальные дорожные графы.",
        "- `floyd_warshall` — O(N³) по времени и O(N²) по памяти; на 1000 вершин",
        "  это уже сотни миллисекунд, что видно в таблице.",
    ]
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description="Собрать docs/PERFORMANCE.md из реального прогона")
    parser.add_argument("--binary", help="путь к performance_test (по умолчанию ищем в build/)")
    parser.add_argument("--runs", type=int, default=7, help="сколько раз прогнать бенчмарк")
    parser.add_argument("--out", default="docs/PERFORMANCE.md", help="куда записать отчёт")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs должен быть >= 1")

    root = Path(__file__).resolve().parent.parent
    binary = find_binary(root, args.binary)
    if binary is None:
        sys.stderr.write(
            f"не найден {BINARY_NAME}: собери проект (cmake --build build) "
            "или передай --binary\n")
        return 1

    samples = collect_runs(binary, args.runs)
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
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(render_report(samples, args.runs, root), encoding="utf-8")
    print(f"точек: {len(samples)}, прогонов: {args.runs}, отчёт: {out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
