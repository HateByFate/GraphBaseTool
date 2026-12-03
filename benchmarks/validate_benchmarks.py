#!/usr/bin/env python3
"""Проверка benchmark-JSON по схеме ``benchmarks/schema/benchmark_row.schema.json``.

Принимает либо JSON Lines (сырой вывод бенчмарка), либо JSON-массив
(``benchmark_results.json`` из ``run_benchmarks.py``). Код возврата 1 —
есть нарушения схемы или строк нет вообще; CI опирается именно на него.

Пример:
    ./build/bin/performance_test | python3 benchmarks/validate_benchmarks.py -

    python3 benchmarks/validate_benchmarks.py results/benchmark_results.json
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

from bench_schema import SCHEMA_VERSION, load_schema, validate_row


def read_text(path: str) -> str:
    if path == "-":
        # Строки от C++-бенчмарка; BOM на Windows-консоли не должен ломать разбор.
        return sys.stdin.buffer.read().decode("utf-8-sig")
    return Path(path).read_text(encoding="utf-8-sig")


def parse_rows(text: str, name: str):
    """Возвращает [(row, where)] и список проблем разбора (не схемы)."""
    rows = []
    problems = []
    stripped = text.lstrip()
    if not stripped:
        return rows, [f"{name}: нет данных"]
    if stripped.startswith("["):
        # Агрегированный файл целиком.
        try:
            data = json.loads(stripped)
        except json.JSONDecodeError as exc:
            return rows, [f"{name}: не разобрать JSON-массив: {exc}"]
        if not isinstance(data, list):
            return rows, [f"{name}: ожидался JSON-массив строк"]
        rows = [(row, f"{name}[{index}]") for index, row in enumerate(data)]
        return rows, problems
    for lineno, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            problems.append(f"{name}:{lineno}: не JSON-строка: {line[:100]}")
            continue
        rows.append((row, f"{name}:{lineno}"))
    if problems and stripped.startswith("{"):
        # Один объект, отформатированный на несколько строк: построчный разбор
        # дал бы по ошибке на каждой строке вместо внятного сообщения.
        try:
            single = json.loads(stripped)
        except json.JSONDecodeError:
            pass
        else:
            if isinstance(single, dict):
                return [(single, f"{name}[0]")], []
    return rows, problems


def summarize(rows) -> str:
    libraries = sorted({str(row.get("library")) for row, _ in rows})
    operations = sorted({str(row.get("operation")) for row, _ in rows})
    versions = sorted({str(row.get("schema_version")) for row, _ in rows})
    return (
        f"строк: {len(rows)}, schema_version: {', '.join(versions)}, "
        f"библиотеки: {', '.join(libraries)}, операции: {', '.join(operations)}"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("paths", nargs="+", help="файлы JSONL/JSON, '-' — stdin")
    parser.add_argument("--schema", help="путь к схеме (по умолчанию — встроенная)")
    parser.add_argument("-v", "--verbose", action="store_true", help="печатать каждую строку")
    args = parser.parse_args()

    try:
        schema = load_schema(args.schema)
    except OSError as exc:
        sys.stderr.write(f"[schema] не прочитать схему {args.schema}: {exc}\n")
        return 1
    except json.JSONDecodeError as exc:
        sys.stderr.write(f"[schema] схема {args.schema} — невалидный JSON: {exc}\n")
        return 1
    problems: list[str] = []
    all_rows = []
    for path in args.paths:
        try:
            text = read_text(path)
        except OSError as exc:
            problems.append(f"{path}: {exc}")
            continue
        rows, parse_problems = parse_rows(text, path)
        problems.extend(parse_problems)
        for row, where in rows:
            row_problems = validate_row(row, schema, where)
            problems.extend(row_problems)
            if args.verbose:
                status = "ok" if not row_problems else f"{len(row_problems)} проблем"
                print(f"{where}: {status}")
        all_rows.extend(rows)

    for problem in problems:
        sys.stderr.write(f"[schema] {problem}\n")

    if problems:
        sys.stderr.write(f"[schema] нарушений: {len(problems)}\n")
        return 1

    if not all_rows:
        sys.stderr.write("[schema] строк нет: нечего проверять\n")
        return 1

    print(f"[schema] ok (schema_version {SCHEMA_VERSION}): {summarize(all_rows)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
