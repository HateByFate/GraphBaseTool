#!/usr/bin/env python3
"""Общее для скриптов вокруг performance_test: поиск бинарника, прогоны, стенд.

Используется ``make_perf_report.py`` (отчёт в docs/PERFORMANCE.md и запись
benchmarks/baseline.json из того же прогона) и ``check_baseline.py`` (сравнение
с baseline). Модуль ничего не печатает в stdout: вывод — дело скриптов.
"""
from __future__ import annotations

import json
import platform
import statistics
import subprocess
import sys
from datetime import date
from pathlib import Path

# Схема строк бенчмарка живёт в benchmarks/: оба скрипта не должны молча
# принимать строки, которые CI считает невалидными.
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "benchmarks"))
from bench_schema import load_schema, validate_row  # noqa: E402

BINARY_NAME = "performance_test"

# Версия формата baseline.json: поднимается только при несовместимой правке.
BASELINE_VERSION = 1

# Порог регрессии: current / baseline. Обычный шум на медиане из нескольких
# прогонов заметно меньше, а вот фиксированные накладные profile_operation
# (~0.1 мс) на дешёвых операциях дают разброс больше — для них порог мягче.
# Живут здесь, потому что их называют и проверка baseline, и docs/PERFORMANCE.md.
DEFAULT_THRESHOLD = 1.25
DEFAULT_NOISY_THRESHOLD = 1.60
DEFAULT_NOISY_BELOW_MS = 0.10
DEFAULT_RUNS = 7

# Порядок операций в отчётах и baseline: от дешёвых к самым дорогим.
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
        # Относительный путь трактуем от корня проекта, как и остальные пути:
        # запуск из другого каталога не должен менять смысл аргумента.
        if not path.is_absolute():
            path = root / path
        return path if path.is_file() else None
    candidates = []
    for folder in ("build/bin", "build/bin/Release", "build/Release", "build"):
        candidates.append(root / folder / BINARY_NAME)
        candidates.append(root / folder / (BINARY_NAME + ".exe"))
    for path in candidates:
        if path.is_file():
            return path
    return None


def cmake_cache_value(root: Path, key: str) -> str | None:
    cache = root / "build" / "CMakeCache.txt"
    if not cache.is_file():
        return None
    # Строки кэша выглядят как KEY:TYPE=VALUE, а ищем по имени без типа.
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("//") or "=" not in line:
            continue
        name, value = line.split("=", 1)
        if name.split(":", 1)[0] == key:
            return value
    return None


def cpu_model() -> str:
    cpuinfo = Path("/proc/cpuinfo")
    if cpuinfo.is_file():
        for line in cpuinfo.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.lower().startswith("model name"):
                return line.split(":", 1)[1].strip()
    return platform.processor() or "неизвестно"


def compiler_line(root: Path) -> str:
    # Ключ без суффикса типа: cmake_cache_value срезает ":FILEPATH" у строки кэша.
    candidate = cmake_cache_value(root, "CMAKE_CXX_COMPILER")
    for executable in (candidate or "c++", "c++", "g++"):
        try:
            result = subprocess.run([executable, "--version"], capture_output=True,
                                    text=True, check=False)
        except OSError:
            continue
        if result.returncode == 0 and result.stdout:
            return result.stdout.splitlines()[0].strip()
    # cl.exe не понимает --version: тогда хотя бы путь из кэша, чтобы смена
    # тулчейна оставалась видна в стенде.
    return candidate or "неизвестно"


def openmp_state(root: Path) -> str:
    enabled = cmake_cache_value(root, "GRAPHBASE_USE_OPENMP")
    flags = cmake_cache_value(root, "OpenMP_CXX_FLAGS")
    if enabled == "ON":
        return f"включена ({flags})" if flags else "ON, но OpenMP не найден"
    if enabled == "OFF":
        return "выключена"
    return "неизвестно"


class BenchmarkError(RuntimeError):
    """Бенчмарк не отработал или выдал не то, что ждёт схема.

    Отдельный тип, а не SystemExit: код возврата у скриптов разный (проверка
    baseline отличает «сломанный прогон» от найденной регрессии), а решение
    принимает вызывающий.
    """


def collect_runs(binary: Path, runs: int) -> dict[tuple[str, int], dict]:
    samples: dict[tuple[str, int], dict] = {}
    schema = load_schema()
    for _ in range(runs):
        result = subprocess.run(
            [str(binary)], capture_output=True, text=True, encoding="utf-8", check=False
        )
        if result.returncode != 0:
            sys.stderr.write(result.stderr)
            raise BenchmarkError(f"{binary} завершился с кодом {result.returncode}")
        for lineno, line in enumerate(result.stdout.splitlines(), 1):
            line = line.strip()
            if not line:
                continue
            # Любая непустая не-JSON строка — расхождение с CI: молча
            # пропустив её, отчёт принял бы неполный прогон за полный.
            if not line.startswith("{"):
                sys.stderr.write(f"[schema] {binary.name}:{lineno}: не JSON-строка: {line[:100]}\n")
                raise BenchmarkError(f"строка {lineno} не является JSON-строкой бенчмарка")
            try:
                row = json.loads(line)
            except json.JSONDecodeError as exc:
                sys.stderr.write(f"[schema] {binary.name}:{lineno}: не JSON: {exc}\n")
                raise BenchmarkError(f"строка {lineno} не разбирается как JSON") from None
            problems = validate_row(row, schema, f"{binary.name}:{lineno}")
            if problems:
                sys.stderr.write("\n".join(f"[schema] {p}" for p in problems) + "\n")
                raise BenchmarkError(f"строка {lineno} не соответствует схеме бенчмарка")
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


def stand_info(root: Path, samples: dict[tuple[str, int], dict]) -> dict:
    """Стенд одним словарём: одинаково пишется в baseline и печатается в отчёте."""
    seeds = sorted({entry["seed"] for entry in samples.values() if entry["seed"] is not None})
    threads = sorted({entry["threads"] for entry in samples.values()
                      if entry["threads"] is not None})
    return {
        "cpu": cpu_model(),
        "os": f"{platform.system()} {platform.release()}",
        "compiler": compiler_line(root),
        "build": cmake_cache_value(root, "CMAKE_BUILD_TYPE") or "неизвестно",
        "openmp": openmp_state(root),
        # Один seed — сравнивать можно; несколько — медиана смешала датасеты;
        # пусто — строки схемы его не несут, сравниваем с оговоркой.
        "seed": seeds[0] if len(seeds) == 1 else None,
        "seeds": seeds,
        "threads": threads,
    }


def build_baseline(samples: dict[tuple[str, int], dict], stand: dict,
                   runs: int, note: str, existing: dict | None = None) -> dict:
    """Baseline из готового прогона: те же медианы, что попадают в отчёт."""
    rows = []
    for operation, size in sorted_keys(samples):
        entry = samples[(operation, size)]
        row = {"operation": operation, "size": size,
               "median_ms": round(statistics.median(entry["times"]), 6)}
        # Рёбра и alias_of — для трассировки: по одному времени не понять,
        # та же это точка или изменился генератор датасета.
        if entry["edges"] is not None:
            row["edges"] = entry["edges"]
        if entry["alias_of"]:
            row["alias_of"] = entry["alias_of"]
        rows.append(row)

    today = date.today().isoformat()
    # created — когда точка отсчёта появилась впервые; обновление его не трогает.
    created = (existing or {}).get("created") or today
    return {
        "baseline_version": BASELINE_VERSION,
        "created": created,
        "updated": today,
        "runs": runs,
        "note": note,
        "stand": {key: value for key, value in stand.items() if key != "seeds"},
        "rows": rows,
    }


def write_text_atomic(path: Path, text: str) -> None:
    """Пишет через временный файл: обрыв не оставит полузаписанный baseline/отчёт."""
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(text, encoding="utf-8")
    tmp.replace(path)


def write_baseline(path: Path, data: dict) -> None:
    write_text_atomic(path, json.dumps(data, ensure_ascii=False, indent=2) + "\n")


def sorted_keys(samples: dict[tuple[str, int], dict]) -> list[tuple[str, int]]:
    """Стабильный порядок точек: известные операции по списку, новые — в конце."""
    known = [op for op in OPERATION_ORDER if any(op == key[0] for key in samples)]
    unknown = sorted({key[0] for key in samples} - set(known))
    order = {name: index for index, name in enumerate(known + unknown)}
    return sorted(samples, key=lambda key: (order[key[0]], key[1]))
