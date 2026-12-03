// Сравнение GraphBaseTool и Boost.Graph на одном и том же графе.
//
// В отличие от boost_benchmark (историческая плотность 10×N рёбер), здесь
// датасет строится общим генератором из bench_dataset.hpp: seed точки зависит
// от (seed, вершин, рёбер), а не от порядка вызовов, поэтому точки сравнимы
// с performance_test.
//
// Вывод — строки JSON Lines по схеме benchmarks/schema/benchmark_row.schema.json,
// library = "GraphBaseTool" или "Boost.Graph".

#include <GraphBaseTool/graph.hpp>

#include "bench_dataset.hpp"
#include "bench_schema.hpp"

#include <boost/graph/adjacency_list.hpp>
#include <boost/graph/dijkstra_shortest_paths.hpp>
#include <boost/graph/floyd_warshall_shortest.hpp>
#include <boost/graph/graph_traits.hpp>
#include <boost/property_map/property_map.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <iostream>
#include <limits>
#include <random>
#include <vector>

namespace {

using BoostGraph = boost::adjacency_list<boost::vecS, boost::vecS, boost::directedS,
                                         boost::no_property,
                                         boost::property<boost::edge_weight_t, double>>;

constexpr const char* kOurs = "GraphBaseTool";
constexpr const char* kBoost = "Boost.Graph";

// Boost обозначает недостижимость максимумом double, мы — бесконечностью.
constexpr double kUnreachable = 1e300;

// Операции Boost требуют своих карт свойств, поэтому графы строятся из одного
// списка рёбер раздельно.
BoostGraph build_boost_graph(std::size_t vertices, const std::vector<routing::Edge>& edges) {
    BoostGraph graph(vertices);
    for (const auto& edge : edges) {
        boost::add_edge(edge.from, edge.to, edge.weight, graph);
    }
    return graph;
}

// Наш dijkstra возвращает только расстояния, поэтому и Boost зовём без
// predecessor_map: иначе конкурент делает лишнюю работу и сравнение нечестное.
void run_boost_dijkstra(const BoostGraph& graph, std::size_t vertices,
                        std::vector<double>& distances) {
    distances.resize(vertices);
    boost::dijkstra_shortest_paths(
        graph, 0,
        boost::distance_map(boost::make_iterator_property_map(
            distances.begin(), boost::get(boost::vertex_index, graph))));
}

void run_boost_floyd(const BoostGraph& graph, std::size_t vertices,
                     std::vector<std::vector<double>>& matrix) {
    matrix.assign(vertices,
                  std::vector<double>(vertices, std::numeric_limits<double>::max()));
    boost::floyd_warshall_all_pairs_shortest_paths(
        graph, matrix, boost::weight_map(boost::get(boost::edge_weight, graph)));
}

bool same_distance(double mine, double theirs) {
    const bool mine_unreachable = !(mine < kUnreachable);
    const bool theirs_unreachable = !(theirs < kUnreachable);
    if (mine_unreachable || theirs_unreachable) {
        return mine_unreachable == theirs_unreachable;
    }
    return std::abs(mine - theirs) <= 1e-9 * std::max(1.0, std::abs(mine));
}

// Сверка результатов до замера: «быстрее, потому что неверно» не должно
// попасть в отчёт.
bool verify_dijkstra(const routing::Graph& ours, const BoostGraph& theirs, std::size_t size,
                     std::size_t edges) {
    const auto mine = ours.dijkstra(0);
    std::vector<double> boost_distances;
    run_boost_dijkstra(theirs, size, boost_distances);
    for (std::size_t vertex = 0; vertex < size; ++vertex) {
        if (!same_distance(mine[vertex], boost_distances[vertex])) {
            std::fprintf(stderr, "verify: dijkstra %zu/%zu, вершина %zu: %.17g vs %.17g\n",
                         size, edges, vertex, mine[vertex], boost_distances[vertex]);
            return false;
        }
    }
    return true;
}

bool verify_floyd(const routing::Graph& ours, const BoostGraph& theirs, std::size_t size,
                  std::size_t edges) {
    const auto mine = ours.floyd_warshall();
    std::vector<std::vector<double>> boost_matrix;
    run_boost_floyd(theirs, size, boost_matrix);
    for (std::size_t from = 0; from < size; ++from) {
        for (std::size_t to = 0; to < size; ++to) {
            if (!same_distance(mine[from][to], boost_matrix[from][to])) {
                std::fprintf(stderr,
                             "verify: floyd_warshall %zu/%zu, пара %zu->%zu: %.17g vs %.17g\n",
                             size, edges, from, to, mine[from][to], boost_matrix[from][to]);
                return false;
            }
        }
    }
    return true;
}

double median(std::vector<double> samples) {
    std::sort(samples.begin(), samples.end());
    return samples[samples.size() / 2];
}

// Медиана времени вызова; прогрев не входит в выборку.
template <class Operation>
double time_ms(Operation&& operation, int runs) {
    operation();
    std::vector<double> samples;
    samples.reserve(static_cast<std::size_t>(runs));
    for (int i = 0; i < runs; ++i) {
        const auto start = std::chrono::steady_clock::now();
        operation();
        const auto stop = std::chrono::steady_clock::now();
        samples.push_back(std::chrono::duration<double, std::milli>(stop - start).count());
    }
    return median(std::move(samples));
}

void emit(const char* library, const char* operation, std::size_t size, std::size_t edges,
          double milliseconds, unsigned long long seed) {
    std::cout << "{\"schema_version\":" << graphbase_bench::kSchemaVersion
              << ",\"unit\":\"" << graphbase_bench::kTimeUnit << "\",\"library\":\"" << library
              << "\",\"operation\":\"" << operation << "\",\"size\":" << size
              << ",\"edges\":" << edges << ",\"time_ms\":" << milliseconds
              << ",\"seed\":" << seed << "}\n";
}

// Результат нужен, чтобы компилятор не выкинул вызов целиком.
volatile double g_sink = 0.0;

}  // namespace

int main() {
    const auto seed = graphbase_bench::read_seed();

    for (const std::size_t size : {std::size_t{100}, std::size_t{200}, std::size_t{500},
                                   std::size_t{1000}}) {
        // Две плотности: 2×N — как в performance_test, 10×N — как в
        // историческом boost_benchmark. На разреженном графе из вершины 0
        // достижимо мало вершин, и замер показывает накладные расходы, а не
        // алгоритм; на 10×N разница реализаций видна.
        for (const std::size_t density : {std::size_t{2}, std::size_t{10}}) {
            const std::size_t edge_count = size * density;
            std::mt19937_64 rng = graphbase_bench::point_rng(seed, size, edge_count);
            const auto edge_list = graphbase_bench::prepare_edges(size, edge_count, rng);

            const auto ours = graphbase_bench::build_graph(size, edge_list);
            const auto theirs = build_boost_graph(size, edge_list);

            if (!verify_dijkstra(ours, theirs, size, edge_count)) {
                return 1;
            }

            // На 1000 вершинах один вызов Дейкстры — десятки микросекунд,
            // поэтому прогонов много.
            const int runs = size >= 1000 ? 200 : 500;

            const double ours_dijkstra = time_ms([&] {
                const auto distances = ours.dijkstra(0);
                g_sink = g_sink + distances.back();
            }, runs);

            const double boost_dijkstra = time_ms([&] {
                std::vector<double> distances;
                run_boost_dijkstra(theirs, size, distances);
                g_sink = g_sink + distances.back();
            }, runs);

            emit(kOurs, "dijkstra", size, edge_count, ours_dijkstra, seed);
            emit(kBoost, "dijkstra", size, edge_count, boost_dijkstra, seed);
        }

        // Флойд не зависит от плотности; сравниваем на разреженном датасете.
        const std::size_t edge_count = size * 2;
        std::mt19937_64 rng = graphbase_bench::point_rng(seed, size, edge_count);
        const auto edge_list = graphbase_bench::prepare_edges(size, edge_count, rng);
        const auto ours = graphbase_bench::build_graph(size, edge_list);
        const auto theirs = build_boost_graph(size, edge_list);

        if (!verify_floyd(ours, theirs, size, edge_count)) {
            return 1;
        }

        // Один вызов Boost.Floyd на 1000 вершин — сотни миллисекунд.
        const int floyd_runs = size >= 500 ? 3 : (size >= 200 ? 10 : 30);

        const double ours_floyd = time_ms([&] {
            const auto matrix = ours.floyd_warshall();
            g_sink = g_sink + matrix[1][size - 2];
        }, floyd_runs);

        // Boost.Floyd — матрица из n строк (n аллокаций) и карта свойств:
        // его штатный способ, подгонять под нас нечестно.
        const double boost_floyd = time_ms([&] {
            std::vector<std::vector<double>> matrix;
            run_boost_floyd(theirs, size, matrix);
            g_sink = g_sink + matrix[1][size - 2];
        }, floyd_runs);

        emit(kOurs, "floyd_warshall", size, edge_count, ours_floyd, seed);
        emit(kBoost, "floyd_warshall", size, edge_count, boost_floyd, seed);
    }

    return g_sink == 12345.0 ? 1 : 0;
}
