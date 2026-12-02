// Пример: A* на сеточном графе с препятствиями.
//
// Вершины — клетки, рёбра — ходы вверх/вниз/влево/вправо с весом 1.
// Эвристика — манхэттенское расстояние: для такой сетки она допустима и
// согласована, поэтому A* находит оптимальный путь.

#include <GraphBaseTool/graph.hpp>

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

constexpr std::size_t kRows = 15;
constexpr std::size_t kCols = 30;

std::size_t vertex_id(std::size_t row, std::size_t col) {
    return row * kCols + col;
}

std::size_t row_of(std::size_t id) {
    return id / kCols;
}

std::size_t col_of(std::size_t id) {
    return id % kCols;
}

// Детерминированная карта: три стены с проходами и две короткие перегородки.
bool is_wall(std::size_t row, std::size_t col) {
    if (row == 0 && col == 0) {
        return false;
    }
    if (row == kRows - 1 && col == kCols - 1) {
        return false;
    }
    if (col == 8 && row != 4) {
        return true;
    }
    if (col == 16 && row != 10) {
        return true;
    }
    if (col == 23 && row != 2) {
        return true;
    }
    if (row == 5 && col >= 10 && col <= 20) {
        return true;
    }
    if (row == 10 && col >= 2 && col <= 6) {
        return true;
    }
    return false;
}

double manhattan(std::size_t from, std::size_t to) {
    const auto drow = static_cast<long long>(row_of(from)) - static_cast<long long>(row_of(to));
    const auto dcol = static_cast<long long>(col_of(from)) - static_cast<long long>(col_of(to));
    return static_cast<double>(std::llabs(drow) + std::llabs(dcol));
}

}  // namespace

int main() {
    routing::Graph graph;
    for (std::size_t i = 0; i < kRows * kCols; ++i) {
        graph.add_vertex();
    }

    for (std::size_t row = 0; row < kRows; ++row) {
        for (std::size_t col = 0; col < kCols; ++col) {
            if (is_wall(row, col)) {
                continue;
            }

            const std::size_t from = vertex_id(row, col);
            if (col + 1 < kCols && !is_wall(row, col + 1)) {
                const std::size_t right = vertex_id(row, col + 1);
                graph.add_edge(from, right, 1.0);
                graph.add_edge(right, from, 1.0);
            }
            if (row + 1 < kRows && !is_wall(row + 1, col)) {
                const std::size_t down = vertex_id(row + 1, col);
                graph.add_edge(from, down, 1.0);
                graph.add_edge(down, from, 1.0);
            }
        }
    }

    const std::size_t start = vertex_id(0, 0);
    const std::size_t goal = vertex_id(kRows - 1, kCols - 1);

    const auto path = graph.a_star(start, goal, manhattan);
    const auto dijkstra_distances = graph.dijkstra(start);

    if (path.empty()) {
        std::cout << "FAIL: grid_astar (путь не найден)\n";
        return 1;
    }

    // Карта: '#' — стена, '.' — свободная клетка, '*' — путь, S/G — концы.
    std::vector<std::string> grid(kRows, std::string(kCols, '.'));
    for (std::size_t row = 0; row < kRows; ++row) {
        for (std::size_t col = 0; col < kCols; ++col) {
            if (is_wall(row, col)) {
                grid[row][col] = '#';
            }
        }
    }
    for (const std::size_t vertex : path) {
        grid[row_of(vertex)][col_of(vertex)] = '*';
    }
    grid[row_of(start)][col_of(start)] = 'S';
    grid[row_of(goal)][col_of(goal)] = 'G';

    for (const auto& line : grid) {
        std::cout << line << '\n';
    }

    const double path_length = static_cast<double>(path.size() - 1);
    std::cout << "\nA*: шагов = " << path.size() - 1
              << ", Dijkstra: расстояние = " << dijkstra_distances[goal] << '\n';

    const bool ok = std::isfinite(dijkstra_distances[goal]) && path.front() == start &&
                    path.back() == goal &&
                    std::fabs(path_length - dijkstra_distances[goal]) < 1e-9;
    std::cout << (ok ? "OK: grid_astar\n" : "FAIL: grid_astar\n");
    return ok ? 0 : 1;
}
