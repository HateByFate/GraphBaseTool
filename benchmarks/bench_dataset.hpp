#pragma once

// Датасет бенчмарков: один генератор для performance_test и сравнения с
// другими библиотеками. Иначе «одни и те же» цифры относятся к разным графам.

#include <GraphBaseTool/graph.hpp>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace graphbase_bench {

// Seed по умолчанию фиксирован: иначе каждый прогон меряет другой граф и
// цифры нельзя сравнивать. Переопределяется через GRAPHBASE_BENCH_SEED.
inline constexpr unsigned long long kDefaultSeed = 20261203;

inline unsigned long long read_seed() {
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

// Seed конкретной точки (вершины, рёбра) выводится из общего seed, а не из
// порядка вызовов: строка с теми же size/edges/seed описывает один и тот же
// граф в performance_test и compare_boost, как бы ни чередовались прогоны.
inline std::mt19937_64 point_rng(unsigned long long seed, std::size_t vertices,
                                 std::size_t edges) {
    // Константы перемешивают младшие биты: у соседних размеров иначе совпадают
    // последовательности, и точки перестают быть независимыми.
    const auto mixed = seed ^
                       (static_cast<unsigned long long>(vertices) * 0x9E3779B97F4A7C15ULL) ^
                       (static_cast<unsigned long long>(edges) * 0xC2B2AE3D27D4EB4FULL);
    return std::mt19937_64(mixed);
}

// Рёбра готовятся заранее: замер graph_creation должен мерить библиотеку
// (add_vertex/add_edge), а не перебор n² пар и shuffle.
inline std::vector<routing::Edge> prepare_edges(std::size_t num_vertices, std::size_t num_edges,
                                                std::mt19937_64& rng) {
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    pairs.reserve(num_vertices * (num_vertices - 1));
    for (std::size_t from = 0; from < num_vertices; ++from) {
        for (std::size_t to = 0; to < num_vertices; ++to) {
            if (from != to) {
                pairs.emplace_back(from, to);
            }
        }
    }
    std::shuffle(pairs.begin(), pairs.end(), rng);

    std::uniform_real_distribution<double> weights(1.0, 100.0);
    std::vector<routing::Edge> edges;
    edges.reserve(std::min(num_edges, pairs.size()));
    for (std::size_t i = 0; i < num_edges && i < pairs.size(); ++i) {
        edges.push_back({pairs[i].first, pairs[i].second, weights(rng)});
    }
    return edges;
}

inline routing::Graph build_graph(std::size_t num_vertices,
                                  const std::vector<routing::Edge>& edges) {
    routing::Graph graph;
    for (std::size_t i = 0; i < num_vertices; ++i) {
        graph.add_vertex();
    }
    for (const auto& edge : edges) {
        graph.add_edge(edge);
    }
    return graph;
}

}  // namespace graphbase_bench
