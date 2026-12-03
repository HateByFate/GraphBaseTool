"""Схема строки benchmark-JSON: версия, общие поля и проверка.

Источник правды по формату — ``benchmarks/schema/benchmark_row.schema.json``.
Этот модуль умеет ровно то, что нужно бенчмаркам: проставить общие поля и
проверить строку по схеме. Внешних зависимостей нет: проверка работает на
stdlib, как и остальной оркестратор, поэтому её можно гонять в CI без pip.

Правило обновления формата:

1. несовместимое изменение (удалили/переименовали обязательное поле или
   поменяли его смысл) — поднять ``SCHEMA_VERSION`` и поправить схему;
2. добавление необязательного поля — схема дополняется, версия не меняется.

CI проверяет реальный вывод ``performance_test`` по этой схеме, поэтому
расхождение между эмиттером и схемой ловится сразу, а не «когда-нибудь».
"""
from __future__ import annotations

import json
import math
from functools import lru_cache
from pathlib import Path

# Должно совпадать с const в схеме: validate_row это тоже проверит.
SCHEMA_VERSION = 1
TIME_UNIT = "ms"

SCHEMA_PATH = Path(__file__).resolve().parent / "schema" / "benchmark_row.schema.json"

_JSON_TYPES = {
    "object": dict,
    "array": list,
    "string": str,
    "boolean": bool,
}


@lru_cache(maxsize=4)
def load_schema(path: Path | str | None = None) -> dict:
    """Читает схему с диска (с кэшем): правки JSON-файла подхватываются без правок кода."""
    return json.loads(Path(path or SCHEMA_PATH).read_text(encoding="utf-8"))


def stamp(row: dict, library: str | None = None) -> dict:
    """Проставляет общие поля строки, не перетирая уже выставленные эмиттером."""
    row.setdefault("schema_version", SCHEMA_VERSION)
    row.setdefault("unit", TIME_UNIT)
    if library is not None:
        row.setdefault("library", library)
    return row


def emit(row: dict, library: str | None = None) -> None:
    """Печатает строку JSON с проставленными общими полями (для python-бенчмарков)."""
    print(json.dumps(stamp(row, library), ensure_ascii=False))


def _type_name(value: object) -> str:
    if value is None:
        return "null"
    if isinstance(value, bool):
        return "boolean"
    if isinstance(value, int):
        return "integer"
    if isinstance(value, float):
        return "number"
    if isinstance(value, str):
        return "string"
    if isinstance(value, list):
        return "array"
    if isinstance(value, dict):
        return "object"
    return type(value).__name__


def _matches_type(value: object, expected: str) -> bool:
    if expected == "number":
        # bool — подкласс int в Python, но в JSON это другой тип.
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    if expected == "integer":
        return isinstance(value, int) and not isinstance(value, bool)
    if expected == "null":
        return value is None
    python_type = _JSON_TYPES.get(expected)
    return True if python_type is None else isinstance(value, python_type)


def _field(path: str) -> str:
    return f"поле {path!r}" if path else "строка"


def _short(value: object, limit: int = 60) -> str:
    """repr для диагностики: гигантское число не должно заслонять сообщение."""
    text = repr(value)
    return text if len(text) <= limit else text[:limit] + "…"


def _validate(value: object, schema: dict, where: str, path: str, problems: list[str]) -> None:
    expected = schema.get("type")
    # Сначала тип: если он не тот, остальные проверки бессмысленны и шумят.
    if expected and not _matches_type(value, expected):
        problems.append(
            f"{where}: {_field(path)} имеет тип {_type_name(value)}, ожидался {expected}"
        )
        return

    if "const" in schema and value != schema["const"]:
        problems.append(
            f"{where}: {_field(path)} = {value!r}, ожидалось {schema['const']!r}"
        )

    if "enum" in schema and value not in schema["enum"]:
        problems.append(
            f"{where}: {_field(path)} = {value!r}, допустимые значения: {schema['enum']}"
        )

    if isinstance(value, (int, float)) and not isinstance(value, bool):
        # NaN/Inf в JSON не бывает, а json.dumps их печатает: ловим явно.
        # Огромное целое (json.loads не ограничивает точность) роняет
        # math.isfinite в OverflowError — это тот же случай «не число».
        try:
            finite = math.isfinite(value)
        except (OverflowError, ValueError):
            finite = False
        if not finite:
            problems.append(f"{where}: {_field(path)} = {_short(value)}, ожидалось конечное число")
        elif "minimum" in schema and value < schema["minimum"]:
            problems.append(f"{where}: {_field(path)} = {_short(value)}, минимум {schema['minimum']}")
        elif "maximum" in schema and value > schema["maximum"]:
            problems.append(f"{where}: {_field(path)} = {_short(value)}, максимум {schema['maximum']}")

    if isinstance(value, str) and "minLength" in schema and len(value) < schema["minLength"]:
        problems.append(
            f"{where}: {_field(path)} пустой, минимум символов {schema['minLength']}"
        )

    if isinstance(value, dict):
        properties = schema.get("properties", {})
        for name in schema.get("required", []):
            if name not in value:
                problems.append(f"{where}: {_field(path + name)} отсутствует (обязательное)")
        for name, subschema in properties.items():
            if name in value:
                _validate(value[name], subschema, where, f"{path + name}" if not path else f"{path}.{name}", problems)
        if schema.get("additionalProperties") is False:
            for name in value:
                if name not in properties:
                    problems.append(f"{where}: неожиданное поле {name!r}")
    elif isinstance(value, list) and "items" in schema:
        for index, item in enumerate(value):
            _validate(item, schema["items"], where, f"{path}[{index}]", problems)


def validate_row(row: object, schema: dict | None = None, where: str = "строка") -> list[str]:
    """Возвращает список проблем; пустой список — строка соответствует схеме."""
    problems: list[str] = []
    # Проверяем `is None`, а не истинность: пустая схема — валидный «ничего не требую».
    if schema is None:
        schema = load_schema()
    _validate(row, schema, where, "", problems)
    return problems


def validate_rows(rows, schema: dict | None = None) -> list[str]:
    """Проверяет последовательность строк; where задаёт вызывающий (файл:строка)."""
    problems: list[str] = []
    for row, where in rows:
        problems.extend(validate_row(row, schema, where))
    return problems
