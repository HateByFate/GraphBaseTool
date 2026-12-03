#!/usr/bin/env python3
"""Тесты обёртки над CLI: запускают собранный ``graphbase`` как процесс.

Гоняются без pytest: ``python3 -m unittest discover -s integrations/python``.
Если бинарь не собран, тесты не падают, а пропускаются — чтобы не ломать
проверку документации на машине без сборки.
"""
from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import graphbase_cli
from graphbase_cli import GraphBase, GraphBaseError, find_binary

try:
    BINARY = find_binary()
except FileNotFoundError as error:  # pragma: no cover - зависит от машины
    BINARY = None
    SKIP_REASON = str(error)
else:
    SKIP_REASON = "graphbase собран"


def require_cli(test):
    return unittest.skipIf(BINARY is None, SKIP_REASON)(test)


class GraphBaseCliTest(unittest.TestCase):
    def setUp(self) -> None:
        self.cli = GraphBase(BINARY)

    @require_cli
    def test_dijkstra_distances_and_path(self) -> None:
        result = self.cli.dijkstra([(0, 1, 2.5), (1, 2, 1.0)], source=0, target=2)

        self.assertEqual(result["schema_version"], 1)
        self.assertEqual(result["algorithm"], "dijkstra")
        self.assertEqual(result["distances"], [0.0, 2.5, 3.5])
        self.assertEqual(result["path"], [0, 1, 2])
        self.assertAlmostEqual(result["path_weight"], 3.5)

    @require_cli
    def test_dijkstra_without_target_has_no_path(self) -> None:
        result = self.cli.dijkstra({"edges": [(0, 1, 1.0)]}, source=0)

        self.assertEqual(result["distances"], [0.0, 1.0])
        self.assertNotIn("path", result)

    @require_cli
    def test_dijkstra_unreachable_is_null(self) -> None:
        # Недостижимая вершина — null: Infinity в JSON недопустим.
        result = self.cli.dijkstra([(1, 2, 1.0)], source=0)
        self.assertEqual(result["graph"]["vertices"], 3)
        self.assertEqual(result["distances"], [0.0, None, None])

    @require_cli
    def test_dijkstra_unreachable_target_has_null_path(self) -> None:
        # Недостижимая пара: путь и его вес — null, а не выдуманные значения.
        result = self.cli.dijkstra([(0, 1, 1.0), (2, 3, 1.0)], source=0, target=3)
        self.assertIsNone(result["path"])
        self.assertIsNone(result["path_weight"])

    @require_cli
    def test_dijkstra_rejects_negative_edge(self) -> None:
        with self.assertRaises(GraphBaseError) as caught:
            self.cli.dijkstra([(0, 1, -1.0)], source=0)
        self.assertEqual(caught.exception.returncode, graphbase_cli.EXIT_INVALID_INPUT)

    @require_cli
    def test_usage_error_keeps_cli_code(self) -> None:
        # Отрицательный индекс CLI не парсит: код 1, а не 2 и не 3.
        with self.assertRaises(GraphBaseError) as caught:
            self.cli.dijkstra([(0, 1, 1.0)], source=-1)
        self.assertEqual(caught.exception.returncode, graphbase_cli.EXIT_USAGE)

    @require_cli
    def test_invalid_json_file_keeps_cli_code(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "broken.json"
            path.write_text("{oops", encoding="utf-8")
            with self.assertRaises(GraphBaseError) as caught:
                self.cli.info(path)

        self.assertEqual(caught.exception.returncode, graphbase_cli.EXIT_INVALID_INPUT)
        self.assertIn("invalid JSON", caught.exception.message)

    @require_cli
    def test_bellman_ford_reports_negative_cycle(self) -> None:
        cycle = [(0, 1, -2.0), (1, 2, 1.0), (2, 0, -1.0)]
        result = self.cli.bellman_ford(cycle, source=0)
        self.assertTrue(result["has_negative_cycle"])

        acyclic = self.cli.bellman_ford([(0, 1, -2.0), (1, 2, 1.0)], source=0)
        self.assertFalse(acyclic["has_negative_cycle"])
        self.assertEqual(acyclic["distances"], [0.0, -2.0, -1.0])

    @require_cli
    def test_floyd_warshall_row(self) -> None:
        result = self.cli.floyd_warshall([(0, 1, 2.5), (1, 2, 1.0)], source=1)

        self.assertEqual(result["algorithm"], "floyd-warshall")
        self.assertEqual(result["source"], 1)
        self.assertEqual(result["distances"], [None, 0.0, 1.0])

    @require_cli
    def test_floyd_warshall_full_matrix_has_zero_diagonal(self) -> None:
        result = self.cli.floyd_warshall([(0, 1, 2.0)])
        matrix = result["distances"]

        self.assertEqual(len(matrix), 2)
        self.assertEqual(matrix[0][0], 0.0)
        self.assertEqual(matrix[1][1], 0.0)
        self.assertEqual(matrix[0][1], 2.0)
        self.assertIsNone(matrix[1][0])

    @require_cli
    def test_edges_as_dicts(self) -> None:
        result = self.cli.dijkstra(
            {"edges": [{"from": 0, "to": 1, "weight": 1.5}]}, source=0
        )
        self.assertEqual(result["distances"], [0.0, 1.5])

    @require_cli
    def test_vertices_key_is_not_trusted(self) -> None:
        # Контракт CLI: размер — из максимального индекса в рёбрах, а не из
        # ключа vertices. Тест фиксирует это, а не желаемое поведение.
        result = self.cli.info({"vertices": 10, "edges": [(0, 1, 1.0)]})
        self.assertEqual(result["graph"]["vertices"], 2)

    @require_cli
    def test_floyd_warshall_negative_diagonal(self) -> None:
        # Отрицательный цикл проявляется отрицательной диагональю.
        result = self.cli.floyd_warshall([(0, 1, -2.0), (1, 0, 1.0)], source=0)
        self.assertLess(result["distances"][0], 0.0)

    @require_cli
    def test_info_from_dot_file(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "map.dot"
            path.write_text(
                "digraph {\n  a -> b [weight=1.5];\n  b -> c;\n}\n",
                encoding="utf-8",
            )
            result = self.cli.info(path)

        self.assertEqual(result["algorithm"], "info")
        self.assertEqual(result["graph"], {"vertices": 3, "edges": 2})
        self.assertEqual(result["stats"]["connected_components"], 1)
        self.assertFalse(result["has_negative_cycle"])

    @require_cli
    def test_missing_graph_file_raises(self) -> None:
        with self.assertRaises(FileNotFoundError):
            self.cli.info("/nonexistent/graph.json")

    @require_cli
    def test_invalid_edge_entry_raises_type_error(self) -> None:
        with self.assertRaises(TypeError):
            self.cli.dijkstra([(0, 1)], source=0)

    def test_explicit_missing_binary_raises(self) -> None:
        with self.assertRaises(FileNotFoundError):
            GraphBase("/nonexistent/graphbase")

    @require_cli
    def test_timeout_is_not_cli_io_error(self) -> None:
        # subprocess нужно успеть запуститься; К=0 даёт таймаут сразу после старта.
        cli = GraphBase(BINARY, timeout=0.0)
        with self.assertRaises(graphbase_cli.GraphBaseTimeout) as caught:
            cli.info([(0, 1, 1.0)])

        self.assertIsNone(caught.exception.returncode)


if __name__ == "__main__":
    unittest.main()
