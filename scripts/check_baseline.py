#!/usr/bin/env python3
"""Сравнение текущего прогона performance_test с зафиксированным baseline.

``benchmarks/baseline.json`` — медианы на конкретном стенде. Это не «эталон
скорости вообще», а точка отсчёта: проверка отвечает на вопрос «стало ли хуже
относительно известного состояния», а не «быстро ли это в абсолюте». Поэтому
baseline привязан к стенду (CPU, компилятор, флаги, seed) и обновляется по
правилу из docs/PERFORMANCE.md, а не по желанию.

Пример:
    python3 scripts/check_baseline.py

Коды возврата: 0 — регрессий нет, 1 — есть, 2 — ошибка ввода или прогона.
Baseline пишет ``scripts/make_perf_report.py --write-baseline``: отчёт и точка
отсчёта должны собираться из одного прогона.
"""
from __future__ import annotations

import argparse
import json
import os
import statistics
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from perf_common import (  # noqa: E402
    BASELINE_VERSION,
    DEFAULT_NOISY_BELOW_MS,
    DEFAULT_NOISY_THRESHOLD,
    DEFAULT_RUNS,
    DEFAULT_THRESHOLD,
    BenchmarkError,
    collect_runs,
    find_binary,
    sorted_keys,
    stand_info,
)

# Ниже этого отношения считаем, что стало заметно быстрее: печатаем, но
# это не повод что-то менять.
IMPROVEMENT_RATIO = 0.80

STAND_FIELDS = ("cpu", "os", "compiler", "build", "openmp")


def format_ms(value: float) -> str:
    return f"{value:.3f}" if value < 10 else f"{value:.1f}"


def load_warning() -> str | None:
    """Загруженная машина делает параллельные замеры шумными: лучше сказать сразу."""
    try:
        load1 = os.getloadavg()[0]
    except OSError:
        return None  # Windows: метрики загрузки в stdlib нет.
    cores = os.cpu_count() or 1
    if load1 > cores / 2:
        return (f"load average {load1:.2f} на {cores} CPU: параллельные замеры шумные, "
                "лучше закрыть фоновые задачи и повторить")
    return None


def fail(message: str) -> SystemExit:
    """Ошибка ввода/конфигурации: код 2, чтобы отличать от найденной регрессии (1)."""
    sys.stderr.write(message + "\n")
    return SystemExit(2)


def load_baseline(path: Path) -> dict:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        raise fail(f"нет baseline: {path}\n"
                   "создать: python3 scripts/make_perf_report.py --write-baseline --note \"причина\"")
    except json.JSONDecodeError as exc:
        raise fail(f"{path}: не разбирается как JSON: {exc}") from None

    if not isinstance(data, dict):
        raise fail(f"{path}: ожидался JSON-объект")
    if data.get("baseline_version") != BASELINE_VERSION:
        raise fail(
            f"{path}: baseline_version={data.get('baseline_version')!r}, "
            f"ожидалось {BASELINE_VERSION}"
        )
    rows = data.get("rows")
    if not isinstance(rows, list) or not rows:
        raise fail(f"{path}: пустой или отсутствующий список rows")
    for index, row in enumerate(rows):
        if not isinstance(row, dict):
            raise fail(f"{path}: rows[{index}] — не объект")
        operation = row.get("operation")
        size = row.get("size")
        if not isinstance(operation, str) or not operation:
            raise fail(f"{path}: rows[{index}].operation должно быть непустой строкой")
        # bool — подкласс int: true в size прошёл бы, но это не размер.
        if not isinstance(size, int) or isinstance(size, bool) or size < 0:
            raise fail(f"{path}: rows[{index}].size должно быть целым >= 0")
        if not isinstance(row.get("median_ms"), (int, float)) \
                or isinstance(row.get("median_ms"), bool) or row["median_ms"] <= 0:
            raise fail(f"{path}: rows[{index}].median_ms должно быть > 0")
    return data


def check_stand(baseline_stand: dict, current_stand: dict,
                warnings: list[str]) -> bool:
    """False — сравнивать нельзя (другой датасет). Остальные отличия — предупреждения."""
    seeds = current_stand.get("seeds") or []
    if len(seeds) > 1:
        sys.stderr.write(f"разные seed в одном прогоне: {seeds}: медиана смешала "
                         "разные датасеты, сравнивать нечего.\n")
        return False
    if not seeds:
        warnings.append("в строках бенчмарка нет seed: датасет не зафиксирован, "
                        "сравнение приблизительное")

    baseline_seed = baseline_stand.get("seed")
    current_seed = seeds[0] if seeds else None
    if baseline_seed is not None and current_seed is not None \
            and baseline_seed != current_seed:
        sys.stderr.write(
            f"seed baseline ({baseline_seed}) не совпадает с текущим "
            f"({current_seed}): датасеты разные, сравнение бессмысленно.\n"
            "Задай GRAPHBASE_BENCH_SEED как в baseline или пересобери baseline.\n"
        )
        return False

    differences = []
    for field in STAND_FIELDS:
        expected = baseline_stand.get(field)
        actual = current_stand.get(field)
        if expected is not None and actual is not None and expected != actual:
            differences.append(f"{field}: {expected!r} -> {actual!r}")
    if differences:
        warnings.append(
            "стенд отличается от baseline, числа могут быть несравнимы: "
            + "; ".join(differences)
        )

    baseline_threads = baseline_stand.get("threads") or []
    current_threads = current_stand.get("threads") or []
    if baseline_threads and current_threads and baseline_threads != current_threads:
        warnings.append(
            f"число потоков floyd_warshall_parallel изменилось: "
            f"{baseline_threads} -> {current_threads}"
        )
    return True


def compare(samples: dict[tuple[str, int], dict], baseline: dict,
            threshold: float, noisy_threshold: float, noisy_below_ms: float):
    """Возвращает (строки таблицы, регрессии, предупреждения)."""
    baseline_rows = {(str(row["operation"]), int(row["size"])): row
                     for row in baseline["rows"]}
    current_keys = set(samples)
    table = []
    regressions = []
    warnings = []

    for key in sorted_keys(samples):
        operation, size = key
        current = statistics.median(samples[key]["times"])
        row = baseline_rows.get(key)
        if row is None:
            table.append((operation, size, None, current, None, "новая"))
            continue

        # Датасет — часть точки отсчёта: при том же seed другое число рёбер
        # значит другой граф, и разница во времени будет читаться как регрессия.
        expected_edges = row.get("edges")
        actual_edges = samples[key]["edges"]
        if expected_edges is not None and actual_edges is not None \
                and expected_edges != actual_edges:
            warnings.append(
                f"{operation} / {size} вершин: рёбер было {expected_edges}, "
                f"стало {actual_edges} — генератор датасета изменился, "
                "сравнение времени недостоверно"
            )

        expected = float(row["median_ms"])
        ratio = current / expected
        limit = noisy_threshold if expected < noisy_below_ms else threshold
        if ratio > limit:
            status = "РЕГРЕССИЯ"
            regressions.append((operation, size, expected, current, ratio, limit))
        elif ratio < IMPROVEMENT_RATIO:
            status = "быстрее"
        else:
            status = "ok"
        table.append((operation, size, expected, current, ratio, status))

    for operation, size in sorted_keys(baseline_rows):
        if (operation, size) not in current_keys:
            warnings.append(
                f"в текущем прогоне нет точки {operation} / {size} вершин — "
                "benchmark изменился, baseline устарел?"
            )
    return table, regressions, warnings


def render_table(table: list[tuple]) -> str:
    header = (f"{'операция'.ljust(26)} {'вершин'.rjust(7)} {'baseline'.rjust(10)} "
              f"{'текущее'.rjust(10)} {'×'.rjust(6)}  статус")
    lines = [header, "-" * len(header)]
    for operation, size, expected, current, ratio, status in table:
        expected_text = format_ms(expected) if expected is not None else "—"
        ratio_text = f"{ratio:.2f}" if ratio is not None else "—"
        lines.append(
            f"{operation.ljust(26)} {size:>7d} {expected_text:>10} "
            f"{format_ms(current):>10} {ratio_text:>6}  {status}")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Сравнить performance_test с benchmarks/baseline.json")
    parser.add_argument("--binary", help="путь к performance_test (по умолчанию ищем в build/)")
    parser.add_argument("--baseline", default="benchmarks/baseline.json",
                        help="файл baseline (по умолчанию benchmarks/baseline.json)")
    parser.add_argument("--runs", type=int, default=DEFAULT_RUNS,
                        help=f"прогонов бенчмарка (по умолчанию {DEFAULT_RUNS})")
    parser.add_argument("--threshold", type=float, default=DEFAULT_THRESHOLD,
                        help=f"порог регрессии (по умолчанию {DEFAULT_THRESHOLD})")
    parser.add_argument("--noisy-threshold", type=float, default=DEFAULT_NOISY_THRESHOLD,
                        help=f"порог для дешёвых операций (по умолчанию {DEFAULT_NOISY_THRESHOLD})")
    parser.add_argument("--noisy-below-ms", type=float, default=DEFAULT_NOISY_BELOW_MS,
                        help=f"«дешёвая» точка, мс (по умолчанию {DEFAULT_NOISY_BELOW_MS})")
    args = parser.parse_args()

    if args.runs < 1:
        parser.error("--runs должен быть >= 1")
    if args.threshold <= 1.0 or args.noisy_threshold <= 1.0:
        parser.error("пороги регрессии должны быть > 1.0")

    root = Path(__file__).resolve().parent.parent
    binary = find_binary(root, args.binary)
    if binary is None:
        sys.stderr.write("не найден performance_test: собери проект "
                         "(cmake --build build) или передай --binary\n")
        return 2

    warning = load_warning()
    if warning:
        sys.stderr.write(f"предупреждение: {warning}\n")

    try:
        samples = collect_runs(binary, args.runs)
    except BenchmarkError as exc:
        sys.stderr.write(f"{exc}\n")
        return 2
    if not samples:
        sys.stderr.write("бенчмарк не выдал ни одной JSON-строки\n")
        return 2

    baseline_path = Path(args.baseline)
    if not baseline_path.is_absolute():
        baseline_path = root / baseline_path

    baseline = load_baseline(baseline_path)
    warnings: list[str] = []
    baseline_runs = baseline.get("runs")
    if isinstance(baseline_runs, int) and baseline_runs != args.runs:
        warnings.append(
            f"baseline снят по {baseline_runs} прогонам, сейчас {args.runs}: "
            "чем меньше прогонов, тем больше шум и риск ложной регрессии")
    if not check_stand(baseline.get("stand", {}), stand_info(root, samples), warnings):
        return 2

    table, regressions, missing = compare(
        samples, baseline, args.threshold, args.noisy_threshold, args.noisy_below_ms)
    print(render_table(table))

    for warning in warnings + missing:
        sys.stderr.write(f"предупреждение: {warning}\n")

    if regressions:
        print()
        for operation, size, expected, current, ratio, limit in regressions:
            print(f"РЕГРЕССИЯ: {operation} / {size} вершин: "
                  f"{format_ms(expected)} -> {format_ms(current)} мс "
                  f"(×{ratio:.2f}, порог ×{limit:.2f})")
        print("\nэто не приговор: проверь стенд и загрузку машины, затем либо чини "
              "регрессию, либо обновляй baseline по правилу из docs/PERFORMANCE.md")
        return 1

    print(f"\nрегрессий нет (порог ×{args.threshold:.2f}, "
          f"для точек < {args.noisy_below_ms:.2f} мс — ×{args.noisy_threshold:.2f})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
