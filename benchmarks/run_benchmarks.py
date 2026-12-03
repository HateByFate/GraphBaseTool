#!/usr/bin/env python3
"""Оркестратор бенчмарков GraphBaseTool.

Запускает C++-бенчмарки (``performance_test``, ``boost_benchmark``) и, если
установлены зависимости, Python-сравнения (``networkx``, ``igraph``). Собирает
строки JSON, пишет ``benchmark_results.json`` / ``benchmark_results.md`` и,
если есть ``matplotlib``, графики.

Работает на Linux и Windows. Тяжёлые зависимости нужны только для графиков;
текстовый отчёт собирается на stdlib. Отсутствующие библиотеки/бинарники
пропускаются с предупреждением, а не роняют весь прогон.
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from collections import defaultdict
from datetime import datetime
from pathlib import Path

# Модуль лежит рядом: запуск как `python3 benchmarks/run_benchmarks.py` кладёт
# каталог скрипта в sys.path, так что импорт работает без установки пакета.
from bench_schema import SCHEMA_VERSION, load_schema, validate_row

# Канонические имена для отчёта: строки эмиттеров приходят с собственным
# `library`, этот словарь приводит встречающиеся написания к одному.
LIBRARY_ALIASES = {
    "performance_test": "GraphBaseTool",
    "graphbasetool": "GraphBaseTool",
    "boost_benchmark": "boost_benchmark",
    "boost": "boost_benchmark",
    "networkx": "networkx",
    "igraph": "igraph",
}


def executable_candidates(base_name: str, root: Path):
    """Где искать собранный бинарник: build/bin (наш вывод), затем Windows-раскладки."""
    suffix = ".exe" if os.name == "nt" else ""
    name = base_name + suffix
    return [
        root / "build" / "bin" / name,
        root / "build" / "bin" / "Release" / name,
        root / "build" / "Release" / name,
        root / "build" / name,
        root / name,
    ]


def find_executable(base_name: str, root: Path):
    for path in executable_candidates(base_name, root):
        if path.is_file():
            return path
    return None


def run_cpp_benchmark(cpp_path: Path, root: Path):
    stem = cpp_path.stem
    exe = find_executable(stem, root)
    if exe is None:
        print(f"[skip] {cpp_path.name}: бинарник не найден (сначала соберите проект)")
        return None
    try:
        result = subprocess.run(
            [str(exe)], capture_output=True, text=True, encoding="utf-8", timeout=1800
        )
    except Exception as exc:  # noqa: BLE001 - хотим пропустить любой сбой запуска
        print(f"[skip] {cpp_path.name}: {exc}")
        return None
    # Диагностика бенчмарка (например, пропущенный размер) — не результаты,
    # но и не мусор: пробрасываем её в вывод, чтобы она не терялась молча.
    if result.stderr.strip():
        print(f"[stderr] {cpp_path.name}:")
        print(result.stderr.strip())
    if result.returncode != 0:
        print(f"[skip] {cpp_path.name}: код возврата {result.returncode}")
        return None
    return result.stdout


def run_py_benchmark(py_path: Path):
    env = os.environ.copy()
    env["PYTHONIOENCODING"] = "utf-8"
    try:
        result = subprocess.run(
            [sys.executable, str(py_path)],
            capture_output=True,
            text=True,
            encoding="utf-8",
            env=env,
            timeout=3600,
        )
    except Exception as exc:  # noqa: BLE001
        print(f"[skip] {py_path.name}: {exc}")
        return None
    if result.returncode != 0:
        print(f"[skip] {py_path.name}: код возврата {result.returncode}")
        if result.stderr.strip():
            print(result.stderr.strip().splitlines()[-1])
        return None
    return result.stdout


def parse_rows(stdout: str, source: str, schema: dict):
    """Разбирает JSON Lines и проверяет каждую строку по схеме.

    Проверяется сырая строка эмиттера: `library`/`schema_version`/`unit` не
    дозаполняются до валидации, иначе «эмиттер перестал их печатать» прошло бы
    незамеченным. Любая непустая не-JSON строка — тоже нарушение: молча
    пропускать её значит терять точки в отчёте.

    Строка, нарушающая схему, в результаты не попадает, но прогон завершается
    с ошибкой — молча отдавать неполные данные нельзя.
    """
    rows = []
    problems = []
    for lineno, line in enumerate(stdout.splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        where = f"{source}:{lineno}"
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            problems.append(f"{where}: не JSON-строка: {line[:100]}")
            continue
        if not isinstance(row, dict):
            problems.append(f"{where}: строка не JSON-объект")
            continue
        row_problems = validate_row(row, schema, where)
        if row_problems:
            problems.extend(row_problems)
            continue
        # library у внешних библиотек может отсутствовать в строке, но тогда
        # это уже ошибка схемы: подставлять имя тут нельзя.
        rows.append(row)
    return rows, problems


def normalize_lib(name: str) -> str:
    key = str(name).lower()
    return LIBRARY_ALIASES.get(key, str(name))


def russian_op_name(op: str) -> str:
    mapping = {
        "graph_creation": "Создание графа",
        "dijkstra": "Алгоритм Дейкстры",
        "dijkstra_optimized": "Дейкстра (optimized)",
        "a_star": "Алгоритм A*",
        "a_star_optimized": "A* (optimized)",
        "bellman_ford": "Алгоритм Беллмана-Форда",
        "floyd_warshall": "Алгоритм Флойда-Уоршелла",
        "floyd_warshall_parallel": "Параллельный Флойд-Уоршелл",
        "negative_cycle": "Поиск отрицательных циклов",
        "memory_profile": "Профилирование памяти",
    }
    return mapping.get(op, op)


def create_report(results, out_dir: Path):
    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    lines = ["# Результаты бенчмарков", "", f"Время выполнения: {now}", ""]

    grouped = defaultdict(lambda: defaultdict(dict))
    op_order = []
    for row in results:
        op = row.get("operation", "?")
        if op not in op_order:
            op_order.append(op)
        size = row.get("size")
        lib = normalize_lib(row.get("library", "Unknown"))
        grouped[op][size][lib] = row

    sizes = sorted(
        {row.get("size") for row in results if isinstance(row.get("size"), int)}
    )

    for op in op_order:
        lines.append(f"## {russian_op_name(op)}")
        lines.append("")
        for size in sizes:
            libs = grouped[op].get(size)
            if not libs:
                continue
            edges = next(
                (r.get("edges") for r in libs.values() if r.get("edges") is not None),
                None,
            )
            lines.append(f"### Граф с {size} вершинами")
            lines.append("")
            lines.append("| Библиотека | Вершины | Рёбра | Время (мс) | Память (МБ) |")
            lines.append("|---|---|---|---|---|")
            for lib, res in sorted(
                libs.items(), key=lambda kv: kv[1].get("time_ms", float("inf"))
            ):
                time_txt = f"{res['time_ms']:.2f}" if "time_ms" in res else "-"
                mem_txt = f"{res['memory_mb']:.2f}" if "memory_mb" in res else "-"
                lines.append(
                    f"| {lib} | {size} | {edges if edges is not None else '-'} "
                    f"| {time_txt} | {mem_txt} |"
                )
            lines.append("")

    report_path = out_dir / "benchmark_results.md"
    report_path.write_text("\n".join(lines), encoding="utf-8")
    return report_path


def create_plots(results, out_dir: Path):
    """Графики опциональны: без matplotlib просто пропускаем."""
    try:
        import matplotlib

        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("[skip] matplotlib не установлен: графики пропущены")
        return

    plt.rcParams["font.family"] = "DejaVu Sans"

    operations = defaultdict(list)
    for row in results:
        operations[row.get("operation", "?")].append(row)

    for metric, ylabel, filename in (
        ("time_ms", "Время (мс)", "benchmark_time_ms.png"),
        ("memory_mb", "Память (МБ)", "benchmark_memory_mb.png"),
    ):
        plt.figure(figsize=(12, 6))
        plotted = False
        for op, data in operations.items():
            points = [(d["size"], d[metric]) for d in data if metric in d and "size" in d]
            if not points:
                continue
            points.sort()
            xs, ys = zip(*points)
            plt.plot(xs, ys, marker="o", label=op)
            plotted = True
        if not plotted:
            plt.close()
            continue
        plt.xlabel("Размер графа")
        plt.ylabel(ylabel)
        plt.title(f"{ylabel}: операции")
        plt.legend()
        plt.grid(True)
        plt.tight_layout()
        plt.savefig(out_dir / filename)
        plt.close()


def parse_args():
    parser = argparse.ArgumentParser(description="Запуск бенчмарков GraphBaseTool")
    parser.add_argument(
        "--root-dir",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="корень проекта (по умолчанию — родитель каталога benchmarks)",
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=None,
        help="каталог результатов (по умолчанию <root>/results)",
    )
    parser.add_argument(
        "--skip-external",
        action="store_true",
        help="не запускать внешние Python-бенчмарки (networkx/igraph)",
    )
    parser.add_argument("--no-plots", action="store_true", help="не строить графики")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    root = args.root_dir.resolve()
    out_dir = (args.out_dir or (root / "results")).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    print(f"Корень проекта: {root}")
    print(f"Каталог результатов: {out_dir}")

    bench_dir = root / "benchmarks"
    targets = []
    if not args.skip_external:
        targets += [bench_dir / "networkx_benchmark.py", bench_dir / "igraph_benchmark.py"]
    targets += [bench_dir / "boost_benchmark.cpp", bench_dir / "performance_test.cpp"]

    results = []
    problems = []
    try:
        schema = load_schema()
    except OSError as exc:
        sys.stderr.write(f"[schema] не прочитать схему: {exc}\n")
        return 1
    except json.JSONDecodeError as exc:
        sys.stderr.write(f"[schema] схема benchmarks/schema/benchmark_row.schema.json — невалидный JSON: {exc}\n")
        return 1
    for target in targets:
        if not target.is_file():
            print(f"[skip] нет файла {target.name}")
            continue
        stdout = (
            run_cpp_benchmark(target, root)
            if target.suffix == ".cpp"
            else run_py_benchmark(target)
        )
        if stdout is None:
            continue
        rows, row_problems = parse_rows(stdout, target.name, schema)
        problems.extend(row_problems)
        if not rows:
            if row_problems:
                print(f"[fail] {target.name}: все строки нарушают схему (см. ниже)")
            else:
                print(f"[skip] {target.name}: нет результатов (зависимость не установлена?)")
            continue
        print(f"[ok] {target.name}: {len(rows)} строк")
        results.extend(rows)

    # Сначала схема, потом «пусто»: иначе расхождение эмиттера со схемой
    # маскируется под «зависимости не установлены», и настоящая причина теряется.
    if problems:
        for problem in problems:
            sys.stderr.write(f"[schema] {problem}\n")
        sys.stderr.write(
            f"[schema] нарушений: {len(problems)} — эмиттер печатает формат "
            f"schema_version {SCHEMA_VERSION}? Отчёт не записан: неполные данные "
            "не должны попадать в артефакты.\n"
        )
        return 1

    if not results:
        print("Нет результатов: соберите проект и/или установите зависимости.")
        return 1

    results_path = out_dir / "benchmark_results.json"
    results_path.write_text(
        json.dumps(results, indent=2, ensure_ascii=False), encoding="utf-8"
    )
    report_path = create_report(results, out_dir)
    if not args.no_plots:
        create_plots(results, out_dir)

    print("Готово:")
    print(f"  {results_path}")
    print(f"  {report_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
