// Пример: маршрутизация по дорожному графу.
//
// Dijkstra от одного города; путь восстанавливается по массиву расстояний,
// который вернул алгоритм (публичного predecessor-API у Graph нет).

#include <GraphBaseTool/graph.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace {

// Двусторонняя дорога: в графе это два направленных ребра.
void add_road(routing::Graph& graph, std::size_t a, std::size_t b, double km) {
    graph.add_edge(a, b, km);
    graph.add_edge(b, a, km);
}

// Расстояния — суммы double, поэтому сравниваем с относительным допуском.
bool almost_equal(double lhs, double rhs) {
    const double scale = std::max({1.0, std::fabs(lhs), std::fabs(rhs)});
    return std::fabs(lhs - rhs) <= 1e-9 * scale;
}

// Восстанавливаем путь по расстояниям: идём назад от goal к start и каждый раз
// ищем вершину candidate, для которой dist[candidate] + w(candidate, current)
// совпадает с dist[current]. Входящие рёбра проверяем через get_edge_weight,
// поэтому алгоритм корректен и для ориентированного графа.
std::vector<std::size_t> reconstruct_path(const routing::Graph& graph,
                                          const std::vector<double>& dist,
                                          std::size_t start, std::size_t goal) {
    if (!std::isfinite(dist[goal])) {
        return {};
    }

    const std::size_t n = graph.vertex_count();
    std::vector<std::size_t> path{goal};
    std::size_t current = goal;
    // Ограничение по числу вершин не даёт зациклиться на рёбрах нулевого веса.
    for (std::size_t step = 0; step < n && current != start; ++step) {
        bool advanced = false;
        for (std::size_t candidate = 0; candidate < n; ++candidate) {
            if (!std::isfinite(dist[candidate])) {
                continue;
            }
            const auto weight = graph.get_edge_weight(candidate, current);
            if (!weight) {
                continue;
            }
            if (almost_equal(dist[candidate] + *weight, dist[current])) {
                path.push_back(candidate);
                current = candidate;
                advanced = true;
                break;
            }
        }
        if (!advanced) {
            return {};  // корректные веса такого не допускают
        }
    }

    if (current != start) {
        return {};
    }

    std::reverse(path.begin(), path.end());
    return path;
}

// Сумма весов рёбер пути; nullopt, если какого-то ребра нет.
std::optional<double> path_length(const routing::Graph& graph,
                                  const std::vector<std::size_t>& path) {
    if (path.empty()) {
        return std::nullopt;
    }

    double total = 0.0;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        const auto weight = graph.get_edge_weight(path[i], path[i + 1]);
        if (!weight) {
            return std::nullopt;
        }
        total += *weight;
    }
    return total;
}

// Печатает маршрут и возвращает true, если путь корректен: начинается в start,
// заканчивается в goal и его длина совпадает с dist[goal].
bool print_route(const routing::Graph& graph, const std::vector<std::string>& names,
                 const std::vector<double>& dist, std::size_t start, std::size_t goal) {
    const auto path = reconstruct_path(graph, dist, start, goal);

    std::cout << names[start] << " -> " << names[goal] << ": ";
    if (path.empty()) {
        std::cout << "маршрута нет\n";
        return false;
    }

    for (std::size_t i = 0; i < path.size(); ++i) {
        if (i != 0) {
            std::cout << " -> ";
        }
        std::cout << names[path[i]];
    }
    std::cout << " (" << std::fixed << std::setprecision(0) << dist[goal] << " км)\n";

    const auto length = path_length(graph, path);
    return path.front() == start && path.back() == goal && length.has_value() &&
           almost_equal(*length, dist[goal]);
}

}  // namespace

int main() {
    routing::Graph graph;
    const std::vector<std::string> names = {
        "Москва", "Тверь", "Санкт-Петербург", "Владимир", "Нижний Новгород",
        "Казань", "Калуга", "Брянск", "Симферополь",
    };
    for (std::size_t i = 0; i < names.size(); ++i) {
        graph.add_vertex();
    }

    // Расстояния по дорогам, км (приблизительно).
    add_road(graph, 0, 1, 180);  // Москва - Тверь
    add_road(graph, 0, 3, 185);  // Москва - Владимир
    add_road(graph, 0, 6, 190);  // Москва - Калуга
    add_road(graph, 1, 2, 530);  // Тверь - Санкт-Петербург
    add_road(graph, 3, 4, 275);  // Владимир - Нижний Новгород
    add_road(graph, 4, 5, 390);  // Нижний Новгород - Казань
    add_road(graph, 6, 7, 220);  // Калуга - Брянск

    // Симферополь намеренно без дорог: показываем недостижимость.
    const auto dist = graph.dijkstra(0);

    std::cout << "Расстояния от Москвы:\n";
    for (std::size_t i = 0; i < names.size(); ++i) {
        std::cout << "  " << names[i] << ": ";
        if (std::isfinite(dist[i])) {
            std::cout << std::fixed << std::setprecision(0) << dist[i] << " км\n";
        } else {
            std::cout << "недостижим\n";
        }
    }

    std::cout << '\n';
    const bool kazan_ok = print_route(graph, names, dist, 0, 5);
    const bool spb_ok = print_route(graph, names, dist, 0, 2);
    const bool unreachable_ok = !print_route(graph, names, dist, 0, 8);

    // Проверка ожиданий: пример заодно служит smoke-тестом.
    const bool ok = kazan_ok && spb_ok && unreachable_ok && std::isfinite(dist[5]) &&
                    std::isfinite(dist[2]) && !std::isfinite(dist[8]) &&
                    almost_equal(dist[2], 710.0) && almost_equal(dist[5], 850.0);
    std::cout << (ok ? "OK: road_routing\n" : "FAIL: road_routing\n");
    return ok ? 0 : 1;
}
