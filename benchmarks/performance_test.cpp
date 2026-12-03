#include <GraphBaseTool/graph.hpp>

#include "bench_dataset.hpp"
#include "bench_schema.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

using namespace routing;
using json = nlohmann::json;

// Датасет общий с другими бенчмарками: см. benchmarks/bench_dataset.hpp.
using graphbase_bench::build_graph;
using graphbase_bench::prepare_edges;
using graphbase_bench::read_seed;

namespace {

constexpr size_t kParallelThreads = 4;

void print_row(const std::string& operation, size_t size, size_t edges, const json& result,
               unsigned long long seed, const json& extra = json::object()) {
    json row = {
        // Общие поля формата: схема benchmarks/schema/benchmark_row.schema.json.
        {"schema_version", graphbase_bench::kSchemaVersion},
        {"unit", graphbase_bench::kTimeUnit},
        {"library", "GraphBaseTool"},
        {"operation", operation},
        {"size", size},
        {"edges", edges},
        {"time_ms", result.at("time_ms")},
        {"memory_mb", result.at("memory_mb")},
        {"seed", seed}
    };
    for (const auto& [key, value] : extra.items()) {
        row[key] = value;
    }
    std::cout << row.dump() << std::endl;
}

}  // namespace

// Функция для тестирования алгоритма Дейкстры
json testDijkstra(Graph& graph, size_t startVertex) {
    graph.reset_performance_stats();
    auto result = graph.profile_operation("dijkstra", [&]() -> std::vector<double> {
        return graph.dijkstra(startVertex);
    });
    return {
        {"operation", "dijkstra"},
        {"size", graph.vertex_count()},
        {"edges", graph.edge_count()},
        {"time_ms", std::chrono::duration<double, std::milli>(result.duration).count()},
        {"memory_mb", result.memory_delta / (1024.0 * 1024.0)}
    };
}

// Функция для тестирования алгоритма A*
json testAStar(Graph& graph, size_t startVertex, size_t endVertex) {
    graph.reset_performance_stats();
    auto heuristic = [](size_t /*from*/, size_t /*to*/) {
        return 0.0; // Простая эвристика для теста
    };
    auto result = graph.profile_operation("a_star", [&]() -> std::vector<size_t> {
        return graph.a_star(startVertex, endVertex, heuristic);
    });
    return {
        {"operation", "a_star"},
        {"size", graph.vertex_count()},
        {"edges", graph.edge_count()},
        {"time_ms", std::chrono::duration<double, std::milli>(result.duration).count()},
        {"memory_mb", result.memory_delta / (1024.0 * 1024.0)}
    };
}

// Функция для тестирования алгоритма Флойда-Уоршелла
json testFloydWarshall(Graph& graph) {
    graph.reset_performance_stats();
    auto result = graph.profile_operation("floyd_warshall", [&]() -> std::vector<std::vector<double>> {
        return graph.floyd_warshall();
    });

    return {
        {"operation", "floyd_warshall"},
        {"size", graph.vertex_count()},
        {"edges", graph.edge_count()},
        {"time_ms", std::chrono::duration<double, std::milli>(result.duration).count()},
        {"memory_mb", static_cast<double>(result.memory_delta) / (1024.0 * 1024.0)}
    };
}

// Создание графа: мерим только add_vertex/add_edge по готовому списку рёбер.
json testGraphCreation(size_t numVertices, const std::vector<Edge>& edges) {
    Graph graph;
    auto result = graph.profile_operation("graph_creation", [&]() -> void {
        graph = build_graph(numVertices, edges);
    });
    return {
        {"operation", "graph_creation"},
        {"size", numVertices},
        {"edges", edges.size()},
        {"time_ms", std::chrono::duration<double, std::milli>(result.duration).count()},
        {"memory_mb", result.memory_delta / (1024.0 * 1024.0)}
    };
}

// Функция для тестирования поиска отрицательных циклов
json testNegativeCycle(Graph& graph) {
    graph.reset_performance_stats();
    auto result = graph.profile_operation("negative_cycle", [&]() -> bool {
        return graph.has_negative_cycle();
    });

    return {
        {"operation", "negative_cycle"},
        {"size", graph.vertex_count()},
        {"edges", graph.edge_count()},
        {"time_ms", std::chrono::duration<double, std::milli>(result.duration).count()},
        {"memory_mb", static_cast<double>(result.memory_delta) / (1024.0 * 1024.0)}
    };
}

// Функция для тестирования алгоритма Беллмана-Форда
json testBellmanFord(Graph& graph, size_t startVertex) {
    graph.reset_performance_stats();
    auto result = graph.profile_operation("bellman_ford", [&]() -> std::pair<std::vector<double>, bool> {
        return graph.bellman_ford(startVertex);
    });
    return {
        {"operation", "bellman_ford"},
        {"size", graph.vertex_count()},
        {"edges", graph.edge_count()},
        {"time_ms", std::chrono::duration<double, std::milli>(result.duration).count()},
        {"memory_mb", result.memory_delta / (1024.0 * 1024.0)}
    };
}

// Функция для тестирования параллельного алгоритма Флойда-Уоршелла
json testFloydWarshallParallel(Graph& graph, size_t num_threads) {
    graph.reset_performance_stats();
    auto result = graph.profile_operation("floyd_warshall_parallel", [&]() -> std::vector<std::vector<double>> {
        return graph.floyd_warshall_parallel(num_threads);
    });
    return {
        {"operation", "floyd_warshall_parallel"},
        {"size", graph.vertex_count()},
        {"edges", graph.edge_count()},
        {"time_ms", std::chrono::duration<double, std::milli>(result.duration).count()},
        {"memory_mb", result.memory_delta / (1024.0 * 1024.0)},
        {"threads", num_threads}
    };
}

// Функция для тестирования оптимизированного алгоритма Дейкстры
json testDijkstraOptimized(Graph& graph, size_t startVertex) {
    graph.reset_performance_stats();
    auto result = graph.profile_operation("dijkstra_optimized", [&]() -> std::vector<double> {
        return graph.dijkstra_optimized(startVertex);
    });
    return {
        {"operation", "dijkstra_optimized"},
        {"size", graph.vertex_count()},
        {"edges", graph.edge_count()},
        {"time_ms", std::chrono::duration<double, std::milli>(result.duration).count()},
        {"memory_mb", result.memory_delta / (1024.0 * 1024.0)}
    };
}

// Функция для тестирования оптимизированного алгоритма A*
json testAStarOptimized(Graph& graph, size_t startVertex, size_t endVertex) {
    graph.reset_performance_stats();
    auto heuristic = [](size_t /*from*/, size_t /*to*/) {
        return 0.0; // Простая эвристика для теста
    };
    auto result = graph.profile_operation("a_star_optimized", [&]() -> std::vector<size_t> {
        return graph.a_star_optimized(startVertex, endVertex, heuristic);
    });
    return {
        {"operation", "a_star_optimized"},
        {"size", graph.vertex_count()},
        {"edges", graph.edge_count()},
        {"time_ms", std::chrono::duration<double, std::milli>(result.duration).count()},
        {"memory_mb", result.memory_delta / (1024.0 * 1024.0)}
    };
}

int main() {
    const unsigned long long seed = read_seed();

    for (size_t size : {100, 200, 500, 1000}) {
        const size_t edge_count = size * 2;
        // Seed точки, а не сквозной rng: датасет не зависит от порядка прогонов.
        std::mt19937_64 rng = graphbase_bench::point_rng(seed, size, edge_count);
        const std::vector<Edge> edge_list = prepare_edges(size, edge_count, rng);

        print_row("graph_creation", size, edge_count, testGraphCreation(size, edge_list), seed);

        // Один и тот же граф для всех алгоритмов: иначе строки отчёта
        // относятся к разным датасетам.
        Graph graph = build_graph(size, edge_list);

        print_row("dijkstra", size, edge_count, testDijkstra(graph, 0), seed);
        print_row("a_star", size, edge_count, testAStar(graph, 0, size - 1), seed);
        print_row("bellman_ford", size, edge_count, testBellmanFord(graph, 0), seed);
        print_row("floyd_warshall", size, edge_count, testFloydWarshall(graph), seed);
        print_row("floyd_warshall_parallel", size, edge_count,
                  testFloydWarshallParallel(graph, kParallelThreads), seed,
                  {{"threads", kParallelThreads}});
        print_row("dijkstra_optimized", size, edge_count, testDijkstraOptimized(graph, 0), seed,
                  {{"alias_of", "dijkstra"}});
        print_row("a_star_optimized", size, edge_count, testAStarOptimized(graph, 0, size - 1),
                  seed, {{"alias_of", "a_star"}});
        print_row("negative_cycle", size, edge_count, testNegativeCycle(graph), seed);
    }

    return 0;
}
