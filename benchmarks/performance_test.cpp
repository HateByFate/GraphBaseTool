#include <GraphBaseTool/graph.hpp>
#include "bench_schema.hpp"
#include <iostream>
#include <chrono>
#include <random>
#include <nlohmann/json.hpp>
#include <vector>
#include <algorithm>
#include <cstdlib>
#include <cerrno>
#include <string>

using namespace routing;
using json = nlohmann::json;

namespace {

// Seed по умолчанию фиксирован: иначе каждый прогон меряет другой граф и
// цифры нельзя сравнивать. Переопределяется через GRAPHBASE_BENCH_SEED.
constexpr unsigned long long kDefaultSeed = 20261203;

constexpr size_t kParallelThreads = 4;

unsigned long long read_seed() {
    if (const char* raw = std::getenv("GRAPHBASE_BENCH_SEED")) {
        errno = 0;
        char* end = nullptr;
        const unsigned long long parsed = std::strtoull(raw, &end, 10);
        // Хвост и переполнение — ошибка ввода; молча брать «12» из «12abc» нельзя.
        if (end != raw && *end == '\0' && errno != ERANGE) {
            return parsed;
        }
    }
    return kDefaultSeed;
}

// Рёбра готовятся заранее: замер graph_creation должен мерить библиотеку
// (add_vertex/add_edge), а не перебор n² пар и shuffle.
std::vector<Edge> prepare_edges(size_t num_vertices, size_t num_edges, std::mt19937_64& rng) {
    std::vector<std::pair<size_t, size_t>> pairs;
    pairs.reserve(num_vertices * (num_vertices - 1));
    for (size_t from = 0; from < num_vertices; ++from) {
        for (size_t to = 0; to < num_vertices; ++to) {
            if (from != to) {
                pairs.emplace_back(from, to);
            }
        }
    }
    std::shuffle(pairs.begin(), pairs.end(), rng);

    std::uniform_real_distribution<double> weights(1.0, 100.0);
    std::vector<Edge> edges;
    edges.reserve(std::min(num_edges, pairs.size()));
    for (size_t i = 0; i < num_edges && i < pairs.size(); ++i) {
        edges.push_back({pairs[i].first, pairs[i].second, weights(rng)});
    }
    return edges;
}

Graph build_graph(size_t num_vertices, const std::vector<Edge>& edges) {
    Graph graph;
    for (size_t i = 0; i < num_vertices; ++i) {
        graph.add_vertex();
    }
    for (const auto& edge : edges) {
        graph.add_edge(edge);
    }
    return graph;
}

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
    std::mt19937_64 rng(seed);

    for (size_t size : {100, 200, 500, 1000}) {
        const size_t edge_count = size * 2;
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
