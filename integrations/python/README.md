# Python-интеграция без биндингов

`graphbase_cli.py` — тонкая обёртка над CLI `graphbase`: `subprocess` плюс
`json`. Алгоритмы не дублируются, ядро остаётся C++, поэтому версии библиотеки
и Python-обёртки не могут разойтись в результатах. Зависимостей, кроме
стандартной библиотеки, нет — `pip install` не нужен.

## Что нужно

Собранный CLI (см. корневой `README.md`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

Обёртка ищет бинарь в таком порядке:

1. явный аргумент `GraphBase("/path/to/graphbase")`;
2. переменная окружения `GRAPHBASE_BIN`;
3. `build/bin/graphbase` и подкаталоги конфигураций (`Release`/`Debug`);
   на Windows — `graphbase.exe`;
4. `PATH`.

## Использование

```python
import sys
sys.path.insert(0, "integrations/python")

from graphbase_cli import GraphBase, GraphBaseError

cli = GraphBase()

# Граф — путь к .json/.dot…
result = cli.dijkstra("examples/road.json", source=0, target=7)

# …или рёбра прямо в коде: список словарей либо тройки (from, to, weight).
result = cli.dijkstra([(0, 1, 2.5), (1, 2, 1.0)], source=0, target=2)
print(result["distances"])   # [0.0, 2.5, 3.5]
print(result["path"])        # [0, 1, 2]
print(result["path_weight"]) # 3.5

# Bellman-Ford: флаг отрицательного цикла обязателен и корректен.
print(cli.bellman_ford([(0, 1, -2.0), (1, 0, 1.0)], source=0)["has_negative_cycle"])

# Floyd-Warshall: строка матрицы или вся матрица.
print(cli.floyd_warshall([(0, 1, 1.0)], source=0)["distances"])

# Статистика: размеры, степени, компоненты, отрицательный цикл.
print(cli.info("map.dot")["stats"])
```

Возвращается ровно тот JSON, который печатает CLI (`schema_version`,
`algorithm`, `graph`, `distances`, `path`, …). Недостижимые вершины — `None`
(в JSON CLI это `null`): `Infinity` не выдумывается. Путь и вес пути для
недостижимой пары тоже `None`.

Размер графа CLI выводит из максимального индекса вершины в рёбрах, поэтому
ключ `vertices` во входном JSON не читается — изолированные вершины так задать
нельзя, нужен файл графа с явными индексами.

## Ошибки

Ненулевой код возврата CLI — исключение `GraphBaseError` с полями
`returncode` и `message` (stderr CLI). Коды как в `cli/graphbase_cli.hpp`:

| код | константа                 | смысл                    |
|-----|---------------------------|--------------------------|
| 1   | `EXIT_USAGE`              | ошибка аргументов        |
| 2   | `EXIT_INVALID_INPUT`      | ошибка входных данных    |
| 3   | `EXIT_IO_ERROR`           | ошибка ввода-вывода      |

```python
try:
    cli.dijkstra([(0, 1, -1.0)], source=0)  # отрицательный вес для Дейкстры
except GraphBaseError as error:
    assert error.returncode == 2
```

Отдельно:

- `GraphBaseTimeout` — CLI не ответил за `timeout` секунд; `returncode is None`.
  Это не код 3: код 3 значит, что CLI отработал и сам сообщил о проблеме с файлом.
- `GraphBaseError` с `returncode = None` — процесс не запустился (нет прав,
  отсутствует DLL на Windows и т. п.).
- `FileNotFoundError` — не найден бинарь или файл графа;
  `TypeError` — граф задан не путём/словарём/рёбрами.

Таймаут по умолчанию 30 секунд (`GraphBase(timeout=None)` — без ограничения).

## Тесты

```bash
python3 -m unittest discover -s integrations/python -p 'test_*.py' -v
```

Те же тесты регистрируются в `ctest` как `python_cli_test`, если при
конфигурации найден Python 3, — тогда покрытие обёртки входит в общий прогон.
Если `graphbase` не собран, тесты пропускаются, а не падают.
