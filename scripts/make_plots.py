#!/usr/bin/env python3
"""Графики производительности из реального прогона performance_test.

Для каждой пары (операция, размер) берётся медиана по нескольким прогонам —
ровно та же величина, что в docs/PERFORMANCE.md. Никаких «нарисованных»
чисел: скрипт запускает собранный бенчмарк и парсит его JSON-строки.

Требуется matplotlib (он есть в benchmarks/requirements.txt). Если системный
Python его не видит, используйте виртуальное окружение проекта:

    .venv/bin/python scripts/make_plots.py --runs 7
    python3 scripts/make_plots.py --runs 7 --binary build/bin/performance_test

Результат — PNG в docs/images/ (2x, тёмная тема, как у GIF).
"""
from __future__ import annotations

import argparse
import json
import statistics
import subprocess
import sys
from pathlib import Path

try:
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.ticker import LogLocator, NullFormatter
except ImportError:  # pragma: no cover - подсказка вместо стектрейса
    sys.stderr.write(
        "не найден matplotlib: установите зависимости бенчмарков\n"
        "  python3 -m pip install -r benchmarks/requirements.txt\n"
        "или запустите из .venv: .venv/bin/python scripts/make_plots.py\n")
    raise SystemExit(1)

# Палитра согласована с GIF: те же акценты, что в кадрах.
BG = "#0d1117"
PANEL = "#161b22"
GRID = "#30363d"
TEXT = "#e6edf3"
MUTED = "#8b949e"
COLORS = {
    "dijkstra": "#3fb950",
    "a_star": "#58a6ff",
    "bellman_ford": "#d29922",
    "negative_cycle": "#f85149",
    "floyd_warshall": "#f85149",
    "floyd_warshall_parallel": "#bc8cff",
    "graph_creation": "#8b949e",
}

LABELS = {
    "dijkstra": "Dijkstra",
    "a_star": "A*",
    "bellman_ford": "Bellman-Ford",
    "floyd_warshall": "Floyd-Warshall",
    "floyd_warshall_parallel": "Floyd-Warshall (parallel)",
    "graph_creation": "Graph creation",
    "negative_cycle": "Negative cycle check",
}


def find_binary(root: Path, explicit: str | None) -> Path:
    if explicit:
        path = Path(explicit)
        if not path.is_absolute():
            path = root / path
        if path.is_file():
            return path
        raise SystemExit(f"не найден бенчмарк: {path}")
    for folder in ("build/bin", "build/bin/Release", "build/Release", "build"):
        for name in ("performance_test", "performance_test.exe"):
            candidate = root / folder / name
            if candidate.is_file():
                return candidate
    raise SystemExit("не найден performance_test: соберите проект (cmake --build build)")


def collect(binary: Path, runs: int) -> dict[tuple[str, int], dict]:
    samples: dict[tuple[str, int], dict] = {}
    for _ in range(runs):
        result = subprocess.run([str(binary)], capture_output=True, text=True,
                                encoding="utf-8", errors="replace")
        if result.returncode != 0:
            sys.stderr.write(result.stderr or "")
            raise SystemExit(f"performance_test завершился с кодом {result.returncode}")
        for line in result.stdout.splitlines():
            line = line.strip()
            if not line.startswith("{"):
                continue
            row = json.loads(line)
            operation = row["operation"]
            size = int(row["size"])
            key = (operation, size)
            bucket = samples.setdefault(key, {"time": [], "memory": [], "edges": size * 2})
            bucket["time"].append(float(row["time_ms"]))
            bucket["memory"].append(float(row.get("memory_mb", 0.0)))
            bucket["edges"] = int(row.get("edges", size * 2))
    for bucket in samples.values():
        bucket["median"] = statistics.median(bucket["time"])
        bucket["min"] = min(bucket["time"])
        bucket["max"] = max(bucket["time"])
    return samples


def series(samples: dict[tuple[str, int], dict], operation: str):
    points = [(size, data["median"]) for (op, size), data in samples.items() if op == operation]
    points.sort()
    return [p[0] for p in points], [p[1] for p in points]


def style_axes(ax, title: str) -> None:
    ax.set_facecolor(PANEL)
    ax.set_xscale("log")
    ax.set_yscale("log")
    ax.grid(True, which="major", color=GRID, linewidth=0.8)
    ax.grid(True, which="minor", color=GRID, linewidth=0.4, alpha=0.5)
    ax.set_title(title, color=TEXT, fontsize=13, pad=12)
    ax.set_xlabel("Вершин (лог. шкала)", color=MUTED)
    ax.set_ylabel("Медиана времени, мс (лог. шкала)", color=MUTED)
    ax.tick_params(colors=MUTED, which="both")
    for spine in ax.spines.values():
        spine.set_color(GRID)


def finish_axes(ax) -> None:
    ax.xaxis.set_major_locator(LogLocator(base=10, numticks=10))
    ax.xaxis.set_minor_formatter(NullFormatter())
    ax.legend(facecolor=PANEL, edgecolor=GRID, labelcolor=TEXT, fontsize=9)


def plot_method(samples: dict[tuple[str, int], dict], operations: list[str], title: str,
                path: Path) -> None:
    fig, ax = plt.subplots(figsize=(7.2, 4.6), dpi=200)
    fig.patch.set_facecolor(BG)
    style_axes(ax, title)
    for operation in operations:
        xs, ys = series(samples, operation)
        if not xs:
            continue
        ax.plot(xs, ys, marker="o", markersize=4.5, linewidth=2.0,
                color=COLORS.get(operation, TEXT), label=LABELS.get(operation, operation))
    finish_axes(ax)
    fig.tight_layout()
    path.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(path, facecolor=BG, bbox_inches="tight")
    plt.close(fig)


def plot_overview(samples: dict[tuple[str, int], dict], path: Path) -> None:
    fig, ax = plt.subplots(figsize=(8.4, 5.2), dpi=200)
    fig.patch.set_facecolor(BG)
    style_axes(ax, "Все основные операции: медиана времени")
    for operation in ("dijkstra", "a_star", "bellman_ford", "floyd_warshall",
                      "floyd_warshall_parallel"):
        xs, ys = series(samples, operation)
        if not xs:
            continue
        ax.plot(xs, ys, marker="o", markersize=4.0, linewidth=1.8,
                color=COLORS.get(operation, TEXT), label=LABELS.get(operation, operation))
    finish_axes(ax)
    fig.tight_layout()
    path.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(path, facecolor=BG, bbox_inches="tight")
    plt.close(fig)


def main() -> int:
    parser = argparse.ArgumentParser(description="PNG-графики из прогона performance_test")
    parser.add_argument("--runs", type=int, default=7, help="прогонов на точку (медиана)")
    parser.add_argument("--binary", help="путь к performance_test")
    parser.add_argument("--out-dir", default="docs/images", help="куда писать PNG")
    args = parser.parse_args()

    root = Path(__file__).resolve().parent.parent
    binary = find_binary(root, args.binary)
    out_dir = Path(args.out_dir)
    if not out_dir.is_absolute():
        out_dir = root / out_dir

    samples = collect(binary, max(1, args.runs))

    plot_method(samples, ["dijkstra"], "Dijkstra", out_dir / "perf_dijkstra.png")
    plot_method(samples, ["a_star"], "A*", out_dir / "perf_astar.png")
    plot_method(samples, ["bellman_ford"], "Bellman-Ford", out_dir / "perf_bellman_ford.png")
    plot_method(samples, ["floyd_warshall", "floyd_warshall_parallel"],
                "Floyd-Warshall: последовательный и параллельный",
                out_dir / "perf_floyd_warshall.png")
    plot_overview(samples, out_dir / "perf_overview.png")

    for operation in ("dijkstra", "a_star", "bellman_ford", "floyd_warshall",
                      "floyd_warshall_parallel"):
        xs, ys = series(samples, operation)
        if xs:
            print(f"{operation:26} {xs[-1]:>5} вершин: {ys[-1]:.3f} мс")
    print(f"графики: {out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
