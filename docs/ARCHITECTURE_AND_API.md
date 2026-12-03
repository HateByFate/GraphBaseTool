# Архитектура и API

Документ фиксирует устройство `GraphBaseTool` и практический ориентир по методам.
Целевой стандарт — C++20.

## Концепция

Библиотека строится вокруг класса `routing::Graph`, который инкапсулирует:

- хранение вершин и рёбер (список смежности);
- алгоритмы поиска путей;
- кэш расстояний и его инвалидацию;
- статистику и профилирование.

Публичный заголовок `include/GraphBaseTool/graph.hpp` не тянет `windows.h` и
`nlohmann/json.hpp`: платформенный код и JSON живут в `src/graph.cpp`.

## Основные сущности

- `routing::Edge` — направленное ребро (`from`, `to`, `weight`).
- `routing::GraphStats` — максимальная/средняя степень, компоненты, связность.
- `routing::ProfilingResult` / `routing::PerformanceStats` — метрики операций.
- `routing::DynamicBitset` — битсет произвольной длины (для достижимости).
- `routing::Graph` — центральный API.

## Базовые операции

- `add_vertex()` — добавить вершину, вернуть её индекс.
- `add_edge(const Edge&)` / `add_edge(from, to, weight)` — добавить ребро;
  повторное ребро обновляет вес.
- `remove_edge(from, to)` — удалить ребро, вернуть `bool`.
- `update_edge_weight(from, to, weight)` — обновить вес существующего ребра.
- `get_neighbors(vertex)` — список исходящих рёбер.
- `has_edge(from, to)` — проверка наличия ребра.
- `get_edge_weight(from, to)` — `std::optional<double>`; `nullopt`, если ребра нет.
- `vertex_count()`, `edge_count()` — размеры графа.

Все методы с индексами бросают `std::out_of_range` при выходе за границы.

## Алгоритмы кратчайших путей

- `dijkstra(start)` — расстояния от одной вершины; только неотрицательные веса,
  иначе `std::invalid_argument`.
- `a_star(start, goal, heuristic)` — шаблонный метод; эвристика вызывается как
  `heuristic(from, to)` и не аллоцируется через `std::function`. Если эвристика
  вернёт `NaN`/`Inf`, метод бросает `std::invalid_argument` (иначе компаратор
  очереди нарушил бы порядок). При несогласованной эвристике путь может быть
  неоптимальным, но это не UB.
- `bellman_ford(start)` — `{distances, has_negative_cycle}`; допускает
  отрицательные веса.
- `has_negative_cycle()` / `get_negative_cycle()` — поиск отрицательного цикла
  в любой компоненте графа (виртуальный источник).
- `floyd_warshall()` — матрица `N×N`, диагональ `0` (кроме вершин на
  отрицательном цикле), недостижимые пары `infinity`.
- `floyd_warshall_parallel(num_threads)` — то же с распараллеливанием по строкам;
  `num_threads == 0` означает «взять аппаратный параллелизм».
- `floyd_warshall_bitset()` — матрица достижимости (`DynamicBitset`), без
  ограничения в 64 вершины.

## Импорт/экспорт

- `load_from_csv(filename)` — строки `from to weight`, `#` — комментарий;
  вершины создаются автоматически по максимальному индексу.
- `load_from_json(filename)` — массив рёбер или объект с полем `edges`.
- `load_from_dot(filename)` — подмножество Graphviz: только `digraph`, цепочки
  `a -> b -> c`, атрибуты `[weight=…]`. `label` используется как вес, только
  если он число (так `to_dot()` пишет вес); нечисловой `label` игнорируется.
  Имя из одних цифр — индекс вершины; прочие имена добавляются новыми вершинами
  после существующих и после последнего числового индекса. Неориентированный
  `graph`, `--`, `subgraph`, порты вершин и `weight` в атрибутах по умолчанию —
  `std::invalid_argument`, а не молчаливая догадка.
- `to_dot()` — экспорт в Graphviz DOT.

## CLI

`graphbase` (`cli/`) — тонкая обёртка: граф из JSON/DOT, результат алгоритма в
JSON. Логика в статической библиотеке `graphbase_cli`, поэтому тесты зовут
`routing::cli::run()` напрямую, без запуска процессов.

- Команды: `dijkstra` (`--from`, опционально `--to` — путь), `bellman-ford`,
  `floyd-warshall` (опционально `--from` — одна строка матрицы), `info`.
- Выход: `schema_version`, `algorithm`, `graph`, `distances`, `path`,
  `path_weight`, `has_negative_cycle`. Недостижимые вершины — `null`:
  `Infinity` не является валидным JSON.
- Путь отдаёт только `dijkstra --to`: библиотека восстанавливает его
  `a_star` с нулевой эвристикой, то есть тем же обходом Дейкстры.
- Коды возврата: `0` — успех, `1` — ошибка аргументов, `2` — ошибка входных
  данных, `3` — ошибка ввода-вывода.

Для интеграции из других языков процесс не нужен вручную: в
`integrations/python/` лежит обёртка `graphbase_cli.py` (`subprocess` + `json`,
только stdlib), коды возврата в ней отображаются в `GraphBaseError`. Это
референсная реализация подхода, а не биндинги: алгоритмы остаются только в C++.

## Производительность и кэш

- `enable_caching(bool)` — включить/выключить кэш расстояний Dijkstra.
- `clear_cache()` — очистить кэш вручную.
- Кэш инвалидируется автоматически при `add_vertex`, `add_edge`, `remove_edge`,
  `update_edge_weight` и загрузке графа.
- `reserve(vertices, edges)` — предвыделение памяти; безопасно при нулях.
- `profile_operation(name, operation)` — замер времени и памяти.
- `get_performance_stats()` / `reset_performance_stats()` — сводка метрик.

Память в профилировании — это **дельта**, а не абсолют:
`ProfilingResult::memory_delta` — прирост RSS за операцию,
`PerformanceStats::peak_memory_delta` — максимум такого прироста. Абсолютный RSS
процесса даёт `get_current_memory_usage()`.

`get_current_memory_usage()` на Linux читает `/proc/self/statm`, на Windows
использует `GetProcessMemoryInfo`. На прочих платформах возвращает `0` — это
означает «замер недоступен», а не «память не используется».

## Статистика

`get_stats()` считает степень вершин и слабую связность (рёбра трактуются как
неориентированные). Для пустого графа возвращает нули и `is_connected == false`.

## Потокобезопасность

Класс не потокобезопасен. Мутации и чтение из разных потоков требуют внешней
синхронизации; кэш и счётчики профилирования — `mutable`.

## Минимальный пример

```cpp
#include <GraphBaseTool/graph.hpp>
#include <iostream>

int main() {
    routing::Graph g;
    const auto a = g.add_vertex();
    const auto b = g.add_vertex();
    g.add_edge({a, b, 5.0});

    const auto distances = g.dijkstra(a);
    std::cout << distances[b] << '\n';
}
```
