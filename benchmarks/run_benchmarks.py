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

# Имя библиотеки по имени скрипта/бинарника.
LIBRARY_BY_SCRIPT = {
    "performance_test": "GraphBaseTool",
    "boost_benchmark": "boost_benchmark",
    "networkx_benchmark": "networkx",
    "igraph_benchmark": "igraph",
}

# Канонические имена для отчёта.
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
    if result.returncode != 0:
        print(f"[skip] {cpp_path.name}: код возврата {result.returncode}")
        if result.stderr.strip():
            print(result.stderr.strip())
        return None
    return result.stdout, LIBRARY_BY_SCRIPT.get(stem, stem)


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
    library = LIBRARY_BY_SCRIPT.get(py_path.stem, py_path.stem)
    return result.stdout, library


def parse_rows(stdout: str, default_library: str):
    rows = []
    for line in stdout.splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            continue
        row.setdefault("library", default_library)
        rows.append(row)
    return rows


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
    for target in targets:
        if not target.is_file():
            print(f"[skip] нет файла {target.name}")
            continue
        output = (
            run_cpp_benchmark(target, root)
            if target.suffix == ".cpp"
            else run_py_benchmark(target)
        )
        if output is None:
            continue
        stdout, library = output
        rows = parse_rows(stdout, library)
        if not rows:
            print(f"[skip] {target.name}: нет результатов (зависимость не установлена?)")
            continue
        print(f"[ok] {target.name}: {len(rows)} строк")
        results.extend(rows)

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
