#include <GraphBaseTool/graph.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include <atomic>

using routing::Edge;
using routing::Graph;

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

double heuristic_zero(std::size_t /*from*/, std::size_t /*to*/) {
    return 0.0;
}

// Уникальный путь во временном каталоге: защита от коллизий между запусками.
std::filesystem::path unique_temp_path(const std::string& stem, const std::string& ext) {
    static std::atomic<std::size_t> counter{0};
    return std::filesystem::temp_directory_path() /
           (stem + "_" + std::to_string(counter.fetch_add(1)) + ext);
}

// Удаляет временный файл при выходе, в том числе когда REQUIRE прерывает тест.
// Владеет путём, поэтому копирование запрещено: копия удалила бы чужой файл.
struct TempFile {
    explicit TempFile(std::filesystem::path file_path) : path(std::move(file_path)) {}
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
    ~TempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }

    std::filesystem::path path;
};

}  // namespace

TEST_CASE("Empty graph is consistent", "[graph][edge-cases]") {
    Graph graph;

    REQUIRE(graph.vertex_count() == 0);
    REQUIRE(graph.edge_count() == 0);

    const auto stats = graph.get_stats();
    REQUIRE(stats.max_degree == 0);
    REQUIRE(stats.avg_degree == 0.0);
    REQUIRE(stats.connected_components == 0);
    REQUIRE_FALSE(stats.is_connected);

    REQUIRE(graph.floyd_warshall().empty());
    REQUIRE(graph.floyd_warshall_bitset().empty());
    REQUIRE_FALSE(graph.has_negative_cycle());
    REQUIRE(graph.get_negative_cycle().empty());

    REQUIRE_THROWS_AS(graph.dijkstra(0), std::out_of_range);
    REQUIRE_THROWS_AS(graph.bellman_ford(0), std::out_of_range);
    REQUIRE_THROWS_AS(graph.has_edge(0, 0), std::out_of_range);
}

TEST_CASE("Single vertex", "[graph][edge-cases]") {
    Graph graph;
    REQUIRE(graph.add_vertex() == 0);
    REQUIRE(graph.vertex_count() == 1);

    REQUIRE(graph.dijkstra(0) == std::vector<double>{0.0});

    const auto distances = graph.floyd_warshall();
    REQUIRE(distances.size() == 1);
    REQUIRE(distances[0][0] == 0.0);

    const auto reachability = graph.floyd_warshall_bitset();
    REQUIRE(reachability.size() == 1);
    REQUIRE(reachability[0].test(0));
}

TEST_CASE("add_edge upserts instead of duplicating", "[graph][edges]") {
    Graph graph;
    graph.add_vertex();
    graph.add_vertex();

    graph.add_edge({0, 1, 5.0});
    REQUIRE(graph.edge_count() == 1);
    REQUIRE(graph.has_edge(0, 1));
    REQUIRE(graph.get_edge_weight(0, 1).has_value());
    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(5.0));

    graph.add_edge({0, 1, 7.0});
    REQUIRE(graph.edge_count() == 1);
    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(7.0));
}

TEST_CASE("update and remove edge", "[graph][edges]") {
    Graph graph;
    graph.add_vertex();
    graph.add_vertex();
    graph.add_edge({0, 1, 1.0});

    graph.update_edge_weight(0, 1, 9.0);
    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(9.0));

    REQUIRE(graph.remove_edge(0, 1));
    REQUIRE_FALSE(graph.has_edge(0, 1));
    REQUIRE(graph.edge_count() == 0);
    REQUIRE_FALSE(graph.remove_edge(0, 1));

    REQUIRE_THROWS_AS(graph.update_edge_weight(0, 1, 2.0), std::invalid_argument);
}

TEST_CASE("Out of range indices throw", "[graph][edge-cases]") {
    Graph graph;
    graph.add_vertex();

    REQUIRE_THROWS_AS(graph.add_edge({0, 1, 1.0}), std::out_of_range);
    REQUIRE_THROWS_AS(graph.get_neighbors(1), std::out_of_range);
    REQUIRE_THROWS_AS(graph.get_edge_weight(1, 0), std::out_of_range);
    REQUIRE_THROWS_AS(graph.remove_edge(1, 0), std::out_of_range);
    REQUIRE_THROWS_AS(graph.update_edge_weight(1, 0, 1.0), std::out_of_range);
    REQUIRE_THROWS_AS(graph.dijkstra(1), std::out_of_range);
}

TEST_CASE("Non-finite weights are rejected", "[graph][edges]") {
    Graph graph;
    graph.add_vertex();
    graph.add_vertex();

    REQUIRE_THROWS_AS(graph.add_edge({0, 1, kInf}), std::invalid_argument);
    REQUIRE_THROWS_AS(graph.add_edge({0, 1, std::numeric_limits<double>::quiet_NaN()}),
                      std::invalid_argument);
}

TEST_CASE("Dijkstra basic, disconnected and cache invalidation", "[graph][dijkstra]") {
    Graph graph;
    for (int i = 0; i < 4; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 1.0});
    graph.add_edge({1, 2, 2.0});
    graph.add_edge({0, 2, 10.0});

    auto distances = graph.dijkstra(0);
    REQUIRE(distances[1] == Catch::Approx(1.0));
    REQUIRE(distances[2] == Catch::Approx(3.0));
    REQUIRE(std::isinf(distances[3]));

    graph.enable_caching(true);
    REQUIRE(graph.dijkstra(0)[2] == Catch::Approx(3.0));

    // Любое изменение графа обязано сбросить кэш.
    graph.add_edge({0, 2, 0.5});
    REQUIRE(graph.dijkstra(0)[2] == Catch::Approx(0.5));

    graph.remove_edge(0, 2);
    REQUIRE(graph.dijkstra(0)[2] == Catch::Approx(3.0));
}

TEST_CASE("Cache invalidates on every mutation", "[graph][cache]") {
    Graph graph;
    for (int i = 0; i < 3; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 1.0});
    graph.add_edge({1, 2, 1.0});
    graph.enable_caching(true);

    REQUIRE(graph.dijkstra(0)[2] == Catch::Approx(2.0));

    graph.update_edge_weight(1, 2, 5.0);
    REQUIRE(graph.dijkstra(0)[2] == Catch::Approx(6.0));

    REQUIRE(graph.add_vertex() == 3);
    REQUIRE(graph.dijkstra(0).size() == 4);

    graph.remove_edge(0, 1);
    REQUIRE(std::isinf(graph.dijkstra(0)[1]));

    // Загрузка в граф, где вершин меньше, чем в файле: загрузчик сам добавляет
    // вершины (ветка add_vertex), кэш тоже должен сброситься.
    Graph loader_graph;
    loader_graph.add_vertex();
    loader_graph.enable_caching(true);
    REQUIRE(loader_graph.dijkstra(0).size() == 1);

    const auto csv_path = unique_temp_path("graphbase_cache", ".csv");
    {
        std::ofstream csv(csv_path);
        csv << "0 2 0.5\n";
    }
    loader_graph.load_from_csv(csv_path.string());
    REQUIRE(loader_graph.vertex_count() == 3);
    REQUIRE(loader_graph.dijkstra(0).size() == 3);
    REQUIRE(loader_graph.dijkstra(0)[2] == Catch::Approx(0.5));
    std::filesystem::remove(csv_path);
}

TEST_CASE("Dijkstra rejects negative weights", "[graph][dijkstra][validation]") {
    Graph graph;
    graph.add_vertex();
    graph.add_vertex();
    graph.add_edge({0, 1, -1.0});

    REQUIRE_THROWS_AS(graph.dijkstra(0), std::invalid_argument);
    REQUIRE_THROWS_AS(graph.a_star(0, 1, heuristic_zero), std::invalid_argument);
}

TEST_CASE("Negative weight counter follows mutations",
          "[graph][dijkstra][cache][validation]") {
    Graph graph;
    const auto a = graph.add_vertex();
    const auto b = graph.add_vertex();
    const auto c = graph.add_vertex();
    graph.add_edge({a, b, 1.0});

    // Первый вызов убеждается, что отрицательных весов нет.
    REQUIRE(graph.dijkstra(a)[b] == Catch::Approx(1.0));

    // update_edge_weight обновляет счётчик: отрицательный вес обязан ловиться.
    graph.update_edge_weight(a, b, -2.0);
    REQUIRE_THROWS_AS(graph.dijkstra(a), std::invalid_argument);
    REQUIRE_THROWS_AS(graph.a_star(a, b, heuristic_zero), std::invalid_argument);

    // Возврат к неотрицательному весу — снова можно считать.
    graph.update_edge_weight(a, b, 3.0);
    REQUIRE(graph.dijkstra(a)[b] == Catch::Approx(3.0));

    // add_edge и remove_edge тоже ведут счётчик.
    graph.add_edge({b, c, -1.0});
    REQUIRE_THROWS_AS(graph.dijkstra(a), std::invalid_argument);
    REQUIRE(graph.remove_edge(b, c));
    REQUIRE(std::isinf(graph.dijkstra(a)[c]));
}

TEST_CASE("Dijkstra matches Bellman-Ford on random non-negative graphs",
          "[graph][dijkstra][random]") {
    std::mt19937_64 rng(20261203);
    std::uniform_real_distribution<double> weight(0.0, 10.0);

    for (int trial = 0; trial < 25; ++trial) {
        const std::size_t n = 2 + rng() % 14;
        Graph graph;
        for (std::size_t i = 0; i < n; ++i) {
            graph.add_vertex();
        }
        for (std::size_t from = 0; from < n; ++from) {
            for (std::size_t to = 0; to < n; ++to) {
                if (from != to && rng() % 4 == 0) {
                    graph.add_edge({from, to, weight(rng)});
                }
            }
        }

        const auto start = rng() % n;
        const auto dijkstra = graph.dijkstra(start);
        const auto [bellman_ford, has_cycle] = graph.bellman_ford(start);
        REQUIRE_FALSE(has_cycle);
        REQUIRE(dijkstra.size() == bellman_ford.size());
        for (std::size_t vertex = 0; vertex < n; ++vertex) {
            if (std::isinf(bellman_ford[vertex])) {
                REQUIRE(std::isinf(dijkstra[vertex]));
            } else {
                REQUIRE(dijkstra[vertex] == Catch::Approx(bellman_ford[vertex]));
            }
        }
    }
}

TEST_CASE("Dijkstra handles many equal weights", "[graph][dijkstra][edge-cases]") {
    // Цепочка из 1000 вершин с одинаковым весом: максимум decrease-key подряд.
    Graph graph;
    const std::size_t n = 1000;
    for (std::size_t i = 0; i < n; ++i) {
        graph.add_vertex();
    }
    for (std::size_t i = 0; i + 1 < n; ++i) {
        graph.add_edge({i, i + 1, 1.0});
    }

    const auto distances = graph.dijkstra(0);
    REQUIRE(distances.size() == n);
    for (std::size_t i = 0; i < n; ++i) {
        REQUIRE(distances[i] == Catch::Approx(static_cast<double>(i)));
    }
}

namespace {

// Эталонный Флойд-Уоршелл без снимков строки: для ациклического графа
// (рёбра только вперёд) он обязан совпадать с библиотечным.
std::vector<std::vector<double>> reference_floyd(const Graph& graph, std::size_t n) {
    std::vector<std::vector<double>> dist(n, std::vector<double>(n, kInf));
    for (std::size_t i = 0; i < n; ++i) {
        dist[i][i] = 0.0;
    }
    for (std::size_t from = 0; from < n; ++from) {
        for (const auto& edge : graph.get_neighbors(from)) {
            dist[from][edge.to] = std::min(dist[from][edge.to], edge.weight);
        }
    }
    for (std::size_t k = 0; k < n; ++k) {
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = 0; j < n; ++j) {
                if (dist[i][k] == kInf || dist[k][j] == kInf) {
                    continue;
                }
                dist[i][j] = std::min(dist[i][j], dist[i][k] + dist[k][j]);
            }
        }
    }
    return dist;
}

}  // namespace

TEST_CASE("Floyd-Warshall matches reference with negative acyclic weights",
          "[graph][floyd][random]") {
    std::mt19937_64 rng(42);
    std::uniform_real_distribution<double> weight(-5.0, 10.0);

    for (int trial = 0; trial < 10; ++trial) {
        const std::size_t n = 3 + rng() % 10;
        Graph graph;
        for (std::size_t i = 0; i < n; ++i) {
            graph.add_vertex();
        }
        // Рёбра только вперёд: циклов нет, отрицательный цикл невозможен.
        for (std::size_t from = 0; from < n; ++from) {
            for (std::size_t to = from + 1; to < n; ++to) {
                if (rng() % 2 == 0) {
                    graph.add_edge({from, to, weight(rng)});
                }
            }
        }

        const auto expected = reference_floyd(graph, n);
        const auto serial = graph.floyd_warshall();
        REQUIRE(serial.size() == n);
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = 0; j < n; ++j) {
                if (std::isinf(expected[i][j])) {
                    REQUIRE(std::isinf(serial[i][j]));
                } else {
                    REQUIRE(serial[i][j] == Catch::Approx(expected[i][j]));
                }
            }
        }
    }
}

TEST_CASE("Parallel Floyd-Warshall matches serial on a large acyclic graph",
          "[graph][floyd][parallel][random]") {
    // 300 вершин — выше kParallelThreshold, поэтому задействован именно
    // параллельный проход с новым циклом без ветвлений.
    std::mt19937_64 rng(7);
    std::uniform_real_distribution<double> weight(-5.0, 10.0);
    const std::size_t n = 300;

    Graph graph;
    for (std::size_t i = 0; i < n; ++i) {
        graph.add_vertex();
    }
    for (std::size_t from = 0; from < n; ++from) {
        for (std::size_t to = from + 1; to < n; ++to) {
            if (rng() % 8 == 0) {
                graph.add_edge({from, to, weight(rng)});
            }
        }
    }

    const auto serial = graph.floyd_warshall();
    const auto parallel = graph.floyd_warshall_parallel(4);
    REQUIRE(serial.size() == n);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            if (std::isinf(serial[i][j])) {
                REQUIRE(std::isinf(parallel[i][j]));
            } else {
                REQUIRE(parallel[i][j] == Catch::Approx(serial[i][j]));
            }
        }
    }
}

TEST_CASE("A* finds path and reports unreachable", "[graph][a-star]") {
    Graph graph;
    for (int i = 0; i < 4; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 1.0});
    graph.add_edge({1, 2, 2.0});
    graph.add_edge({0, 2, 10.0});

    const auto path = graph.a_star(0, 2, heuristic_zero);
    REQUIRE(path == std::vector<std::size_t>{0, 1, 2});

    const auto missing = graph.a_star(0, 3, heuristic_zero);
    REQUIRE(missing.empty());

    // Та же точка входа, что и у бенчмарков.
    const auto legacy_path = graph.a_star_optimized(0, 2, heuristic_zero);
    REQUIRE(legacy_path == path);
}

TEST_CASE("A* rejects non-finite heuristic", "[graph][a-star][validation]") {
    Graph graph;
    graph.add_vertex();
    graph.add_vertex();
    graph.add_edge({0, 1, 1.0});

    const auto nan_heuristic = [](std::size_t, std::size_t) {
        return std::numeric_limits<double>::quiet_NaN();
    };
    REQUIRE_THROWS_AS(graph.a_star(0, 1, nan_heuristic), std::invalid_argument);

    const auto inf_heuristic = [](std::size_t, std::size_t) { return kInf; };
    REQUIRE_THROWS_AS(graph.a_star(0, 1, inf_heuristic), std::invalid_argument);
}

TEST_CASE("A* rejects non-finite heuristic on expansion", "[graph][a-star][validation]") {
    Graph graph;
    for (int i = 0; i < 3; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 1.0});
    graph.add_edge({1, 2, 1.0});

    // Конечна на старте, но NaN для вершины 1: проверка срабатывает при push,
    // а не только на старте.
    const auto heuristic = [](std::size_t from, std::size_t /*to*/) {
        return from == 1 ? std::numeric_limits<double>::quiet_NaN() : 0.0;
    };
    REQUIRE_THROWS_AS(graph.a_star(0, 2, heuristic), std::invalid_argument);
}

TEST_CASE("Bellman-Ford handles negative edges without cycle", "[graph][bellman-ford]") {
    Graph graph;
    for (int i = 0; i < 3; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 4.0});
    graph.add_edge({1, 2, -2.0});
    graph.add_edge({0, 2, 5.0});

    const auto [distances, has_cycle] = graph.bellman_ford(0);
    REQUIRE_FALSE(has_cycle);
    REQUIRE(distances[1] == Catch::Approx(4.0));
    REQUIRE(distances[2] == Catch::Approx(2.0));
}

TEST_CASE("Bellman-Ford flags reachable negative cycle", "[graph][bellman-ford]") {
    Graph graph;
    for (int i = 0; i < 3; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 1.0});
    graph.add_edge({1, 2, -2.0});
    graph.add_edge({2, 1, -2.0});

    const auto [distances, has_cycle] = graph.bellman_ford(0);
    (void)distances;
    REQUIRE(has_cycle);
}

TEST_CASE("Bellman-Ford ignores negative cycle unreachable from start",
          "[graph][bellman-ford]") {
    Graph graph;
    for (int i = 0; i < 5; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 1.0});
    // Отрицательный цикл 2 <-> 3 в отдельной компоненте.
    graph.add_edge({2, 3, -1.0});
    graph.add_edge({3, 2, -1.0});

    const auto [distances, has_cycle] = graph.bellman_ford(0);
    REQUIRE_FALSE(has_cycle);
    REQUIRE(distances[1] == Catch::Approx(1.0));
    REQUIRE(std::isinf(distances[2]));
    REQUIRE(std::isinf(distances[3]));
    // Глобальная проверка при этом цикл видит.
    REQUIRE(graph.has_negative_cycle());
}

TEST_CASE("Negative cycle is found in any component", "[graph][negative-cycle]") {
    Graph graph;
    for (int i = 0; i < 4; ++i) {
        graph.add_vertex();
    }
    // Вершина 0 изолирована, отрицательный цикл 1 -> 2 -> 3 -> 1.
    graph.add_edge({1, 2, -1.0});
    graph.add_edge({2, 3, -1.0});
    graph.add_edge({3, 1, -1.0});

    REQUIRE(graph.has_negative_cycle());

    const auto cycle = graph.get_negative_cycle();
    REQUIRE(cycle.size() == 3);
    for (std::size_t i = 0; i < cycle.size(); ++i) {
        const std::size_t from = cycle[i];
        const std::size_t to = cycle[(i + 1) % cycle.size()];
        REQUIRE(graph.has_edge(from, to));
    }
}

TEST_CASE("Negative cycle survives huge-magnitude weights", "[graph][negative-cycle][overflow]") {
    // Сумма весов порядка -1e308 переполняет double в -inf; детектор обязан
    // считать в более широком типе. На MSVC long double == double, там
    // расширенного диапазона нет — тест пропускается.
    if (std::numeric_limits<long double>::max() <= std::numeric_limits<double>::max()) {
        SKIP("long double has no extended range on this platform");
    }

    Graph graph;
    for (int i = 0; i < 3; ++i) {
        graph.add_vertex();
    }
    constexpr double kHuge = -1.0e308;
    graph.add_edge({0, 1, kHuge});
    graph.add_edge({1, 2, kHuge});
    graph.add_edge({2, 0, kHuge});

    REQUIRE(graph.has_negative_cycle());
    REQUIRE(graph.get_negative_cycle().size() == 3);

    const auto [distances, has_cycle] = graph.bellman_ford(0);
    (void)distances;
    REQUIRE(has_cycle);
}

TEST_CASE("Floyd-Warshall distances, infinity and diagonal", "[graph][floyd]") {
    Graph graph;
    for (int i = 0; i < 4; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 3.0});
    graph.add_edge({1, 2, 2.0});
    graph.add_edge({0, 2, 10.0});
    graph.add_edge({2, 3, 1.0});

    const auto distances = graph.floyd_warshall();
    REQUIRE(distances.size() == 4);
    REQUIRE(distances[0][2] == Catch::Approx(5.0));
    REQUIRE(distances[0][3] == Catch::Approx(6.0));
    REQUIRE(std::isinf(distances[3][0]));
    for (std::size_t i = 0; i < 4; ++i) {
        REQUIRE(distances[i][i] == 0.0);
    }
}

TEST_CASE("Floyd-Warshall supports negative weights", "[graph][floyd]") {
    Graph graph;
    for (int i = 0; i < 3; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, -2.0});
    graph.add_edge({1, 2, -3.0});
    graph.add_edge({0, 2, 10.0});

    const auto distances = graph.floyd_warshall();
    REQUIRE(distances[0][2] == Catch::Approx(-5.0));
}

TEST_CASE("Floyd-Warshall marks negative cycle on diagonal", "[graph][floyd]") {
    Graph graph;
    for (int i = 0; i < 3; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 1.0});
    graph.add_edge({1, 2, -2.0});
    graph.add_edge({2, 0, -2.0});

    const auto distances = graph.floyd_warshall();
    REQUIRE(distances[0][0] < 0.0);
    REQUIRE(distances[1][1] < 0.0);
    REQUIRE(distances[2][2] < 0.0);
}

TEST_CASE("Parallel Floyd-Warshall matches serial", "[graph][floyd][parallel]") {
    // N выше порога kParallelThreshold (256), чтобы реально идти
    // параллельной веткой, а не последовательным fallback.
    constexpr std::size_t n = 300;
    Graph graph;
    for (std::size_t i = 0; i < n; ++i) {
        graph.add_vertex();
    }
    // Только рёбра вперёд: нижний треугольник остаётся недостижимым (inf).
    for (std::size_t i = 0; i + 1 < n; ++i) {
        graph.add_edge({i, i + 1, 1.0 + static_cast<double>(i % 5) * 0.5});
    }
    for (std::size_t i = 0; i + 2 < n; ++i) {
        graph.add_edge({i, i + 2, 2.0 + static_cast<double>(i % 3)});
    }

    const auto serial = graph.floyd_warshall();
    const auto parallel = graph.floyd_warshall_parallel(4);
    const auto parallel_auto = graph.floyd_warshall_parallel(0);

    REQUIRE(parallel.size() == serial.size());
    REQUIRE(parallel_auto.size() == serial.size());
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            REQUIRE(std::isinf(parallel[i][j]) == std::isinf(serial[i][j]));
            REQUIRE(std::isinf(parallel_auto[i][j]) == std::isinf(serial[i][j]));
            if (!std::isinf(serial[i][j])) {
                REQUIRE(parallel[i][j] == Catch::Approx(serial[i][j]));
                REQUIRE(parallel_auto[i][j] == Catch::Approx(serial[i][j]));
            }
        }
    }
}

TEST_CASE("Parallel Floyd-Warshall matches serial with negative cycle",
          "[graph][floyd][parallel]") {
    // Регрессия: серийная ветка читала dist[i][k] уже обновлённым внутри
    // прохода, параллельная — из снимка, и при dist[k][k] < 0 матрицы
    // расходились.
    constexpr std::size_t n = 300;
    Graph graph;
    for (std::size_t i = 0; i < n; ++i) {
        graph.add_vertex();
    }
    for (std::size_t i = 0; i + 1 < n; ++i) {
        graph.add_edge({i, i + 1, 1.0});
    }
    // Отрицательный цикл 0 -> 1 -> 2 -> 0 суммарного веса -3.
    graph.add_edge({1, 2, -2.0});
    graph.add_edge({2, 0, -2.0});

    REQUIRE(graph.has_negative_cycle());

    const auto serial = graph.floyd_warshall();
    REQUIRE(serial[0][0] < 0.0);

    const auto parallel = graph.floyd_warshall_parallel(4);
    REQUIRE(parallel.size() == serial.size());
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            REQUIRE(std::isinf(parallel[i][j]) == std::isinf(serial[i][j]));
            if (!std::isinf(serial[i][j])) {
                REQUIRE(parallel[i][j] == Catch::Approx(serial[i][j]));
            }
        }
    }
}

TEST_CASE("Reachability bitset works beyond 64 vertices", "[graph][floyd][bitset]") {
    constexpr std::size_t n = 100;
    Graph graph;
    for (std::size_t i = 0; i < n; ++i) {
        graph.add_vertex();
    }
    for (std::size_t i = 0; i + 1 < n; ++i) {
        graph.add_edge({i, i + 1, 1.0});
    }

    const auto reachability = graph.floyd_warshall_bitset();
    REQUIRE(reachability.size() == n);
    REQUIRE(reachability[0].test(n - 1));
    REQUIRE(reachability[0].test(0));
    REQUIRE_FALSE(reachability[n - 1].test(0));
}

TEST_CASE("DynamicBitset rejects size that would overflow word count",
          "[bitset][edge-cases]") {
    // (bits + 63) / 64 переполнялось и давало пустой words_ при огромном size_.
    REQUIRE_THROWS_AS(routing::DynamicBitset(std::numeric_limits<std::size_t>::max()),
                      std::length_error);
}

TEST_CASE("Self-loop and graph statistics", "[graph][stats]") {
    Graph graph;
    for (int i = 0; i < 3; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 0, 1.0});
    graph.add_edge({0, 1, 1.0});

    const auto stats = graph.get_stats();
    REQUIRE(stats.max_degree == 2);
    REQUIRE(stats.avg_degree == Catch::Approx(2.0 / 3.0));
    REQUIRE(stats.connected_components == 2);
    REQUIRE_FALSE(stats.is_connected);

    REQUIRE(graph.dijkstra(0)[0] == 0.0);
}

TEST_CASE("reserve handles zero and non-zero sizes", "[graph][reserve]") {
    Graph graph;
    REQUIRE_NOTHROW(graph.reserve(0, 0));
    REQUIRE_NOTHROW(graph.reserve(5, 10));
    graph.add_vertex();
    REQUIRE_NOTHROW(graph.reserve(5, 10));
}

TEST_CASE("CSV and JSON loaders create vertices", "[graph][io]") {
    const TempFile csv_file{unique_temp_path("graphbase_test_load", ".csv")};
    const TempFile json_file{unique_temp_path("graphbase_test_load", ".json")};
    const auto& csv_path = csv_file.path;
    const auto& json_path = json_file.path;

    {
        std::ofstream csv(csv_path);
        csv << "# comment\n";
        csv << "0 1 2.5\n";
        csv << "1 2 3.0\n";
    }
    {
        std::ofstream json(json_path);
        json << R"({"edges":[{"from":0,"to":1,"weight":4.0},{"from":1,"to":2,"weight":1.5}]})";
    }

    Graph from_csv;
    from_csv.load_from_csv(csv_path.string());
    REQUIRE(from_csv.vertex_count() == 3);
    REQUIRE(*from_csv.get_edge_weight(0, 1) == Catch::Approx(2.5));
    REQUIRE(*from_csv.get_edge_weight(1, 2) == Catch::Approx(3.0));

    Graph from_json;
    from_json.load_from_json(json_path.string());
    REQUIRE(from_json.vertex_count() == 3);
    REQUIRE(*from_json.get_edge_weight(0, 1) == Catch::Approx(4.0));

    REQUIRE_THROWS_AS(from_csv.load_from_csv("/nonexistent/path.csv"), std::runtime_error);
}

TEST_CASE("Loaders reject absurd vertex indices", "[graph][io][validation]") {
    const TempFile csv_file{unique_temp_path("graphbase_huge_index", ".csv")};
    {
        std::ofstream csv(csv_file.path);
        csv << "0 20000000 1.0\n";
    }

    Graph graph;
    REQUIRE_THROWS_AS(graph.load_from_csv(csv_file.path.string()), std::invalid_argument);

    const TempFile json_file{unique_temp_path("graphbase_huge_index", ".json")};
    {
        std::ofstream json(json_file.path);
        json << R"({"edges":[{"from":0,"to":20000000,"weight":1.0}]})";
    }

    Graph json_graph;
    REQUIRE_THROWS_AS(json_graph.load_from_json(json_file.path.string()), std::invalid_argument);
}

TEST_CASE("DOT export contains vertices and edges", "[graph][io]") {
    Graph graph;
    graph.add_vertex();
    graph.add_vertex();
    graph.add_edge({0, 1, 2.0});

    const std::string dot = graph.to_dot();
    REQUIRE(dot.find("digraph") != std::string::npos);
    REQUIRE(dot.find("0 -> 1") != std::string::npos);
}

TEST_CASE("Caching keeps per-start results and survives toggling", "[graph][cache]") {
    Graph graph;
    for (int i = 0; i < 4; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 1.0});
    graph.add_edge({1, 2, 2.0});
    graph.add_edge({2, 3, 3.0});
    graph.enable_caching(true);

    const auto from_0 = graph.dijkstra(0);
    // Заполняем вторую запись кэша через обёртку: она должна работать с тем же кэшем.
    const auto from_1 = graph.dijkstra_optimized(1);
    REQUIRE(from_0[3] == Catch::Approx(6.0));
    REQUIRE(from_1[3] == Catch::Approx(5.0));
    REQUIRE(std::isinf(from_1[0]));

    // Обе записи живут в кэше независимо друг от друга.
    REQUIRE(graph.dijkstra(0) == from_0);
    REQUIRE(graph.dijkstra(1) == from_1);

    // Переключение кэша не меняет семантику.
    graph.enable_caching(false);
    REQUIRE(graph.dijkstra(0) == from_0);
    graph.enable_caching(true);
    REQUIRE(graph.dijkstra(0) == from_0);
}

TEST_CASE("clear_cache is a safe no-op for empty and populated cache", "[graph][cache]") {
    Graph graph;
    REQUIRE_NOTHROW(graph.clear_cache());  // пустой граф, кэш ещё выключен

    for (int i = 0; i < 3; ++i) {
        graph.add_vertex();
    }
    graph.add_edge({0, 1, 2.0});
    graph.add_edge({1, 2, 3.0});
    graph.enable_caching(true);

    // Содержимое кэша ненаблюдаемо через публичный API, поэтому проверяем
    // только безопасность вызова и неизменность результатов после очистки.
    const auto expected = graph.dijkstra(0);
    REQUIRE_NOTHROW(graph.clear_cache());
    REQUIRE_NOTHROW(graph.clear_cache());
    REQUIRE(graph.dijkstra(0) == expected);
}

TEST_CASE("Profiling collects results", "[graph][profiling]") {
    Graph graph;
    graph.add_vertex();
    graph.add_vertex();
    graph.add_edge({0, 1, 1.0});

    const auto result = graph.profile_operation("noop", [] {});
    REQUIRE(result.operation_name == "noop");

    const auto stats = graph.get_performance_stats();
    REQUIRE(stats.total_operations == 1);
    REQUIRE(stats.operation_times.size() == 1);

    graph.reset_performance_stats();
    REQUIRE(graph.get_performance_stats().total_operations == 0);

    REQUIRE_NOTHROW(graph.get_current_memory_usage());
}

TEST_CASE("Memory usage reports resident memory when the OS exposes it",
          "[graph][profiling][platform]") {
    Graph graph;

#if defined(__linux__)
    // Контракт: 0 — «замер недоступен». Без procfs проверять > 0 нельзя.
    if (!std::ifstream("/proc/self/statm")) {
        WARN("procfs is not mounted: memory measurement is unavailable by contract");
        REQUIRE(graph.get_current_memory_usage() == 0);
        return;
    }
    REQUIRE(graph.get_current_memory_usage() > 0);
#elif defined(_WIN32)
    // GetProcessMemoryInfo может быть недоступен в песочнице: 0 допустим.
    const auto usage = graph.get_current_memory_usage();
    if (usage == 0) {
        WARN("GetProcessMemoryInfo is unavailable: measurement returns 0 by contract");
    }
#else
    // На прочих платформах замера нет — 0 это «нет данных», а не «0 байт».
    REQUIRE(graph.get_current_memory_usage() == 0);
#endif
}
