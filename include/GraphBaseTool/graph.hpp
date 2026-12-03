#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <queue>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace routing {

// Направленное ребро взвешенного графа.
struct Edge {
    std::size_t from = 0;
    std::size_t to = 0;
    double weight = 0.0;
};

// Результат профилирования одной операции.
struct ProfilingResult {
    std::string operation_name;
    std::chrono::nanoseconds duration{0};
    // Прирост RSS за время операции, в байтах. Там, где замер недоступен, — 0.
    std::size_t memory_delta = 0;
};

// Сводка по собранным метрикам.
struct PerformanceStats {
    std::vector<ProfilingResult> operation_times;
    std::size_t total_operations = 0;
    // Максимальный прирост RSS среди операций, в байтах.
    std::size_t peak_memory_delta = 0;
    double average_duration_ns = 0.0;
};

// Агрегированные характеристики графа.
struct GraphStats {
    std::size_t max_degree = 0;
    double avg_degree = 0.0;
    std::size_t connected_components = 0;
    bool is_connected = false;
};

// Динамический битсет без ограничения в 64 бита.
class DynamicBitset {
public:
    DynamicBitset() = default;
    explicit DynamicBitset(std::size_t bits);

    void set(std::size_t pos);
    [[nodiscard]] bool test(std::size_t pos) const;
    void operator|=(const DynamicBitset& other);
    [[nodiscard]] std::size_t size() const noexcept { return size_; }

private:
    std::vector<std::uint64_t> words_;
    std::size_t size_ = 0;
};

// Взвешенный направленный граф.
//
// Инварианты:
//   * индексы вершин — size_t, выход за границы бросает std::out_of_range;
//   * веса рёбер конечны (NaN/Inf отклоняются при добавлении);
//   * Dijkstra/A* требуют неотрицательных весов и бросают std::invalid_argument;
//   * A* бросает std::invalid_argument, если эвристика вернула неконечное
//     значение (NaN/Inf), — иначе компаратор очереди нарушил бы порядок;
//   * Bellman-Ford/Floyd-Warshall поддерживают отрицательные веса;
//   * кэш инвалидируется при любом изменении графа.
//
// Класс не потокобезопасен: мутации и чтение из разных потоков требуют
// внешней синхронизации.
class Graph {
public:
    Graph() = default;

    // --- Построение графа ---
    std::size_t add_vertex();
    void add_edge(const Edge& edge);
    void add_edge(std::size_t from, std::size_t to, double weight);
    bool remove_edge(std::size_t from, std::size_t to);
    void update_edge_weight(std::size_t from, std::size_t to, double weight);

    // --- Запросы ---
    [[nodiscard]] std::size_t vertex_count() const noexcept { return vertex_count_; }
    [[nodiscard]] std::size_t edge_count() const noexcept { return edge_count_; }
    [[nodiscard]] bool has_edge(std::size_t from, std::size_t to) const;
    [[nodiscard]] std::optional<double> get_edge_weight(std::size_t from, std::size_t to) const;
    [[nodiscard]] std::vector<Edge> get_neighbors(std::size_t vertex) const;

    // --- Кратчайшие пути ---
    [[nodiscard]] std::vector<double> dijkstra(std::size_t start) const;
    [[nodiscard]] std::vector<double> dijkstra_optimized(std::size_t start) const {
        return dijkstra(start);
    }

    // Эвристика вызывающего кода: heuristic(from, to). Должна быть конечной,
    // иначе std::invalid_argument. При несогласованной эвристике путь может
    // быть неоптимальным (но не UB).
    template <std::invocable<std::size_t, std::size_t> Heuristic>
    [[nodiscard]] std::vector<std::size_t> a_star(std::size_t start, std::size_t goal,
                                                  Heuristic heuristic) const;

    template <std::invocable<std::size_t, std::size_t> Heuristic>
    [[nodiscard]] std::vector<std::size_t> a_star_optimized(std::size_t start, std::size_t goal,
                                                            Heuristic heuristic) const {
        return a_star(start, goal, std::move(heuristic));
    }

    // Возвращает {расстояния, есть ли отрицательный цикл, достижимый из start}.
    [[nodiscard]] std::pair<std::vector<double>, bool> bellman_ford(std::size_t start) const;

    // Отрицательный цикл в любой компоненте графа.
    [[nodiscard]] bool has_negative_cycle() const;
    [[nodiscard]] std::vector<std::size_t> get_negative_cycle() const;

    // --- Все пары вершин ---
    // При отрицательном цикле матрица не является расстояниями кратчайших
    // путей, но последовательная и параллельная ветки возвращают одинаковый
    // результат на одном и том же входе.
    [[nodiscard]] std::vector<std::vector<double>> floyd_warshall() const;
    [[nodiscard]] std::vector<std::vector<double>> floyd_warshall_parallel(
        std::size_t num_threads) const;
    // Матрица достижимости (без ограничения в 64 вершины).
    [[nodiscard]] std::vector<DynamicBitset> floyd_warshall_bitset() const;

    // --- Загрузка и экспорт ---
    void load_from_csv(const std::string& filename);
    void load_from_json(const std::string& filename);
    // Подмножество Graphviz: только `digraph`, цепочки `a -> b -> c`,
    // атрибуты `[weight=…]` (`label` — запасной источник веса, если он число,
    // как в to_dot; нечисловой label игнорируется), комментарии `//`, `/* */`,
    // `#`. Неориентированный `graph`, `--`, `subgraph` и weight в атрибутах по
    // умолчанию — ошибка входных данных. Имя из одних цифр — индекс вершины;
    // остальные имена добавляются новыми вершинами после существующих и после
    // последнего числового индекса.
    void load_from_dot(const std::string& filename);
    [[nodiscard]] std::string to_dot() const;

    // --- Кэширование ---
    void enable_caching(bool enable);
    void clear_cache();

    // --- Предвыделение памяти ---
    // Целевой размер применяется и к уже добавленным вершинам, и к тем, что
    // будут добавлены после вызова.
    void reserve(std::size_t vertices, std::size_t edges);

    // --- Статистика ---
    [[nodiscard]] GraphStats get_stats() const;

    // --- Профилирование ---
    ProfilingResult profile_operation(const std::string& name,
                                      const std::function<void()>& operation) const;
    [[nodiscard]] PerformanceStats get_performance_stats() const;
    void reset_performance_stats();
    [[nodiscard]] std::size_t get_current_memory_usage() const;

private:
    struct InternalEdge {
        std::size_t to;
        double weight;
    };

    void validate_vertex(std::size_t vertex) const;
    void validate_no_negative_weights() const;
    void invalidate_cache() const;
    [[nodiscard]] std::vector<std::vector<double>> floyd_warshall_init() const;

    std::vector<std::vector<InternalEdge>> adjacency_;
    std::size_t vertex_count_ = 0;
    std::size_t edge_count_ = 0;
    // Целевая ёмкость списка рёбер на вершину из reserve(); применяется в
    // add_vertex() к вершинам, добавленным после предвыделения.
    std::size_t reserve_edges_per_vertex_ = 0;

    bool caching_enabled_ = false;
    mutable std::unordered_map<std::size_t, std::vector<double>> distance_cache_;

    // Число рёбер с отрицательным весом. Ведётся при мутациях, поэтому
    // проверка dijkstra/a_star («отрицательных весов нет») — сравнение с нулём,
    // а не сканирование всех рёбер. const-методы ничего не пишут.
    std::size_t negative_edge_count_ = 0;

    mutable std::vector<ProfilingResult> profiling_results_;
    mutable std::size_t peak_memory_delta_ = 0;
    mutable std::size_t total_operations_ = 0;
};

template <std::invocable<std::size_t, std::size_t> Heuristic>
std::vector<std::size_t> Graph::a_star(std::size_t start, std::size_t goal,
                                       Heuristic heuristic) const {
    validate_vertex(start);
    validate_vertex(goal);
    validate_no_negative_weights();

    const std::size_t n = vertex_count_;
    const double inf = std::numeric_limits<double>::infinity();

    std::vector<double> g_score(n, inf);
    std::vector<double> f_score(n, inf);
    std::vector<std::size_t> came_from(n, n);
    std::vector<bool> closed(n, false);

    g_score[start] = 0.0;
    const double start_estimate = heuristic(start, goal);
    if (!std::isfinite(start_estimate)) {
        throw std::invalid_argument("a_star: heuristic must be finite");
    }
    f_score[start] = start_estimate;

    using Node = std::pair<double, std::size_t>;
    std::priority_queue<Node, std::vector<Node>, std::greater<>> open;
    open.push({f_score[start], start});

    while (!open.empty()) {
        const auto [current_f, current] = open.top();
        open.pop();

        // Устаревшая запись: у вершины уже есть лучшая оценка.
        if (current_f > f_score[current]) {
            continue;
        }
        if (closed[current]) {
            continue;
        }
        if (current == goal) {
            std::vector<std::size_t> path;
            for (std::size_t v = goal; v != n; v = came_from[v]) {
                path.push_back(v);
            }
            std::reverse(path.begin(), path.end());
            return path;
        }

        closed[current] = true;
        for (const auto& edge : adjacency_[current]) {
            const std::size_t next = edge.to;
            if (closed[next]) {
                continue;
            }
            const double tentative = g_score[current] + edge.weight;
            if (tentative < g_score[next]) {
                const double estimate = heuristic(next, goal);
                if (!std::isfinite(estimate)) {
                    throw std::invalid_argument("a_star: heuristic must be finite");
                }
                came_from[next] = current;
                g_score[next] = tentative;
                f_score[next] = tentative + estimate;
                open.push({f_score[next], next});
            }
        }
    }

    return {};  // путь не найден
}

}  // namespace routing
