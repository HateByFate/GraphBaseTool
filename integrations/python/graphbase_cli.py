#!/usr/bin/env python3
"""Обёртка над CLI ``graphbase``: интеграция из Python без биндингов.

Библиотека на C++ остаётся единственным источником правды: здесь только
``subprocess`` и ``json``. Граф можно передать путём к файлу (``.json``/``.dot``)
или списком рёбер — тогда он пишется во временный JSON и удаляется после вызова.

Зависимостей, кроме стандартной библиотеки, нет.

Пример::

    from graphbase_cli import GraphBase

    cli = GraphBase()  # или GraphBase("/path/to/graphbase")
    result = cli.dijkstra([(0, 1, 2.5), (1, 2, 1.0)], source=0, target=2)
    result["distances"]   # [0.0, 2.5, 3.5]
    result["path"]        # [0, 1, 2]
"""
from __future__ import annotations

import json
import os
import shutil
import subprocess
import tempfile
from contextlib import contextmanager
from pathlib import Path
from typing import Any, Iterator, Sequence

__all__ = [
    "GraphBase",
    "GraphBaseError",
    "GraphBaseTimeout",
    "find_binary",
    "EXIT_OK",
    "EXIT_USAGE",
    "EXIT_INVALID_INPUT",
    "EXIT_IO_ERROR",
]

# Коды возврата CLI — копия cli/graphbase_cli.hpp, чтобы вызывающий код мог
# различать «плохие аргументы», «плохой граф» и «нет файла», не разбирая текст.
EXIT_OK = 0
EXIT_USAGE = 1
EXIT_INVALID_INPUT = 2
EXIT_IO_ERROR = 3

# Граф на входе: путь к .json/.dot либо уже готовое описание рёбер.


class GraphBaseError(RuntimeError):
    """Ошибка вызова CLI.

    ``returncode`` — код возврата CLI (1/2/3, см. ``EXIT_*``) либо ``None``,
    если процесс не дошёл до нормального завершения: не запустился вовсе.
    ``message`` — stderr CLI без форматирования.
    """

    def __init__(self, returncode: "int | None", message: str) -> None:
        text = message.strip() or "без диагностики"
        prefix = "graphbase" if returncode is None else f"graphbase (код {returncode})"
        super().__init__(f"{prefix}: {text}")
        self.returncode = returncode
        self.message = message.strip()


class GraphBaseTimeout(GraphBaseError):
    """CLI не ответил за ``timeout`` секунд; ``returncode`` — ``None``.

    Таймаут не выдаётся за ошибку ввода-вывода CLI: код 3 означает, что CLI
    отработал и сам сообщил о проблеме с файлом.
    """

    def __init__(self, timeout: "float | None") -> None:
        super().__init__(None, f"не ответил за {timeout} с")
        self.timeout = timeout


def find_binary(explicit: "str | os.PathLike[str] | None" = None) -> str:
    """Найти исполняемый файл ``graphbase``.

    Порядок: явный аргумент, переменная окружения ``GRAPHBASE_BIN``, типовые
    места в дереве сборки проекта, затем ``PATH``. Ошибка — ``FileNotFoundError``,
    потому что «не собрано» и «неверный путь» — разные проблемы.
    """
    if explicit is not None:
        path = Path(explicit)
        if not path.is_file():
            raise FileNotFoundError(f"graphbase не найден по пути: {path}")
        return str(path)

    from_env = os.environ.get("GRAPHBASE_BIN")
    if from_env:
        path = Path(from_env)
        if not path.is_file():
            raise FileNotFoundError(f"GRAPHBASE_BIN указывает на отсутствующий файл: {path}")
        return str(path)

    # Модуль лежит в <корень>/integrations/python/, поэтому корень — parents[2].
    # Имена и каталоги — как их создаёт CMake: на Windows нужен .exe, у MSVC
    # к нему добавляется подкаталог конфигурации.
    root = Path(__file__).resolve().parents[2]
    names = ("graphbase.exe", "graphbase") if os.name == "nt" else ("graphbase",)
    directories = (
        root / "build" / "bin",
        root / "build" / "bin" / "Release",
        root / "build" / "bin" / "Debug",
        root / "build" / "Release",
        root / "build" / "Debug",
    )
    for directory in directories:
        for name in names:
            candidate = directory / name
            if candidate.is_file():
                return str(candidate)

    from_path = shutil.which("graphbase")
    if from_path:
        return from_path

    raise FileNotFoundError(
        "graphbase не найден: соберите проект (cmake --build build) "
        "или задайте GRAPHBASE_BIN / передайте путь в GraphBase(...)"
    )


def _normalize_edges(edges: Sequence[Any]) -> list[dict[str, Any]]:
    """Привести рёбра к виду CLI: список словарей from/to/weight."""
    normalized: list[dict[str, Any]] = []
    for edge in edges:
        if isinstance(edge, dict):
            normalized.append(edge)
        elif isinstance(edge, (list, tuple)) and len(edge) == 3:
            source, target, weight = edge
            normalized.append({"from": source, "to": target, "weight": weight})
        else:
            raise TypeError(
                "ребро должно быть словарём или тройкой (from, to, weight), "
                f"получено: {edge!r}"
            )
    return normalized


@contextmanager
def _graph_file(graph: Any) -> Iterator[str]:
    """Отдать CLI путь к графу; временный файл для «inline»-описания.

    Размер графа CLI выводит из максимального индекса вершины в рёбрах, поэтому
    ключ ``vertices`` во входном JSON не читается: изолированные вершины так
    задать нельзя. Для этого нужен файл графа или рёбра с явными индексами.
    """
    if isinstance(graph, (str, os.PathLike)):
        path = Path(graph)
        if not path.is_file():
            raise FileNotFoundError(f"файл графа не найден: {path}")
        yield str(path)
        return

    if isinstance(graph, dict):
        # Рёбра могут быть и словарями, и тройками: CLI принимает только словари,
        # поэтому нормализуем и здесь. Копия — чтобы не менять объект вызывающего.
        payload: Any = dict(graph)
        if "edges" in payload and isinstance(payload["edges"], (list, tuple)):
            payload["edges"] = _normalize_edges(payload["edges"])
    elif isinstance(graph, (list, tuple)):
        payload = {"edges": _normalize_edges(graph)}
    else:
        raise TypeError(
            "граф — путь к файлу, словарь или последовательность рёбер, "
            f"получено: {type(graph).__name__}"
        )

    # Файл пишем и закрываем до запуска CLI: на Windows graphbase не откроет
    # файл, который ещё держит Python.
    descriptor, name = tempfile.mkstemp(prefix="graphbase-", suffix=".json")
    try:
        with os.fdopen(descriptor, "w", encoding="utf-8") as stream:
            json.dump(payload, stream, ensure_ascii=False)
        yield name
    finally:
        try:
            os.unlink(name)
        except OSError:
            # Удаление временного файла не должно маскировать ошибку алгоритма.
            pass


class GraphBase:
    """Вызовы алгоритмов через CLI ``graphbase``; результат — разобранный JSON."""

    def __init__(
        self,
        binary: "str | os.PathLike[str] | None" = None,
        timeout: "float | None" = 30.0,
    ) -> None:
        self._binary = find_binary(binary)
        self._timeout = timeout

    @property
    def binary(self) -> str:
        """Путь к найденному исполняемому файлу CLI."""
        return self._binary

    def dijkstra(self, graph: Any, source: int, target: "int | None" = None) -> dict[str, Any]:
        """Расстояния от ``source``; с ``target`` — ещё и путь, и его вес."""
        return self._call("dijkstra", graph, source=source, target=target)

    def bellman_ford(self, graph: Any, source: int) -> dict[str, Any]:
        """Расстояния и корректный флаг ``has_negative_cycle``."""
        return self._call("bellman-ford", graph, source=source)

    def floyd_warshall(self, graph: Any, source: "int | None" = None) -> dict[str, Any]:
        """Строка ``source`` матрицы всех пар (или вся матрица, если не задан)."""
        return self._call("floyd-warshall", graph, source=source)

    def info(self, graph: Any) -> dict[str, Any]:
        """Размеры, степени, компоненты связности и признак отрицательного цикла."""
        return self._call("info", graph)

    def _call(
        self,
        command: str,
        graph: Any,
        source: "int | None" = None,
        target: "int | None" = None,
    ) -> dict[str, Any]:
        argv = [self._binary, command]
        with _graph_file(graph) as path:
            argv += ["--graph", path]
            if source is not None:
                argv += ["--from", str(source)]
            if target is not None:
                argv += ["--to", str(target)]
            return self._run(argv)

    def _run(self, argv: list[str]) -> dict[str, Any]:
        try:
            proc = subprocess.run(
                argv,
                capture_output=True,
                text=True,
                # encoding для Windows: консоль по умолчанию не UTF-8.
                encoding="utf-8",
                errors="replace",
                timeout=self._timeout,
                check=False,
            )
        except subprocess.TimeoutExpired as exc:
            raise GraphBaseTimeout(self._timeout) from exc
        except OSError as exc:
            # FileNotFoundError сюда тоже попадает: бинарь исчез после поиска,
            # нет прав на запуск, отсутствует DLL. Это не код возврата CLI.
            raise GraphBaseError(None, f"не удалось запустить {argv[0]}: {exc}") from exc

        if proc.returncode != EXIT_OK:
            detail = proc.stderr or proc.stdout
            raise GraphBaseError(proc.returncode, detail)

        try:
            return json.loads(proc.stdout)
        except json.JSONDecodeError as exc:
            # Пустой/битый stdout — уже баг CLI, но падать надо понятно.
            raise GraphBaseError(
                EXIT_IO_ERROR, f"ожидался JSON на stdout, получено: {proc.stdout[:200]!r}"
            ) from exc
