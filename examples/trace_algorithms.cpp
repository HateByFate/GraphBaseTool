// Headless-трассировки для README: A*, Bellman-Ford и Floyd-Warshall.
//
// Как и examples/dijkstra_trace.cpp, пошаговое состояние снимается здесь же:
// публичный API не отдаёт трассировку. Но итог каждого алгоритма сверяется с
// библиотекой (Graph::a_star, Graph::bellman_ford, Graph::floyd_warshall),
// поэтому кадры не могут разойтись с реальным результатом: при расхождении
// процесс завершается с кодом 1.
//
// Кадры — SVG; GIF собирает scripts/render_demo.py через ImageMagick.
//
// Использование:
//   trace_algorithms --algo <astar|bellman-ford|floyd-warshall|all> [--out DIR]
// Без --out кадры пишутся во временный каталог и удаляются после проверки.

#include <GraphBaseTool/graph.hpp>

#include "svg_canvas.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <queue>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using trace_svg::Canvas;
using trace_svg::Point;

constexpr double kInf = std::numeric_limits<double>::infinity();

bool close_enough(double lhs, double rhs) {
    if (std::isnan(lhs) || std::isnan(rhs)) {
        return false;
    }
    if (std::isinf(lhs) || std::isinf(rhs)) {
        return std::isinf(lhs) && std::isinf(rhs) && (lhs > 0) == (rhs > 0);
    }
    return std::abs(lhs - rhs) <= 1e-9 * std::max({1.0, std::abs(lhs), std::abs(rhs)});
}

bool vectors_match(const std::vector<double>& lhs, const std::vector<double>& rhs) {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        if (!close_enough(lhs[i], rhs[i])) {
            return false;
        }
    }
    return true;
}

std::filesystem::path unique_dir(const std::string& tag) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    static std::random_device entropy;
    return std::filesystem::temp_directory_path() /
           ("graphbase-trace-" + tag + "-" + std::to_string(stamp) + "-" +
            std::to_string(entropy()));
}

bool prepare_dir(const std::filesystem::path& dir, std::string& error) {
    std::error_code code;
    std::filesystem::create_directories(dir, code);
    if (code) {
        error = "не удалось создать " + dir.string() + ": " + code.message();
        return false;
    }
    std::filesystem::directory_iterator entries(dir, code);
    if (code) {
        error = "не удалось прочитать " + dir.string() + ": " + code.message();
        return false;
    }
    for (const auto& entry : entries) {
        const std::string name = entry.path().filename().string();
        if (entry.path().extension() == ".svg" && name.rfind("frame_", 0) == 0) {
            std::filesystem::remove(entry.path(), code);
            if (code) {
                error = "не удалось удалить " + entry.path().string() + ": " + code.message();
                return false;
            }
        }
    }
    return true;
}

bool write_frame(const std::filesystem::path& dir, std::size_t index, double width,
                 double height, const std::function<void(Canvas&)>& draw) {
    std::ostringstream name;
    name << "frame_" << std::setw(3) << std::setfill('0') << index << ".svg";
    std::ofstream out(dir / name.str());
    if (!out) {
        return false;
    }
    Canvas canvas(out, width, height);
    canvas.begin();
    draw(canvas);
    canvas.end();
    out.flush();
    return static_cast<bool>(out);
}

void legend_entry(Canvas& canvas, double x, double y, const char* color, const char* label) {
    canvas.circle(x, y, 7.0, color);
    canvas.text(x + 15.0, y + 4.0, label, 12.0, "#8b949e", "start");
}

// ---------------------------------------------------------------------------
// A*: сетка с препятствиями, манхэттенская эвристика.
// ---------------------------------------------------------------------------

constexpr std::size_t kACols = 16;
constexpr std::size_t kARows = 10;
constexpr double kACell = 48.0;
constexpr double kAMargin = 36.0;
constexpr double kARadius = 13.0;

std::size_t a_id(std::size_t row, std::size_t col) { return row * kACols + col; }
std::size_t a_row(std::size_t id) { return id / kACols; }
std::size_t a_col(std::size_t id) { return id % kACols; }

bool a_wall(std::size_t row, std::size_t col) {
    if (row == 0 && col == 0) {
        return false;
    }
    if (row == kARows - 1 && col == kACols - 1) {
        return false;
    }
    if (col == 5 && row != 2) {
        return true;
    }
    if (col == 10 && row != 7) {
        return true;
    }
    if (row == 4 && col >= 2 && col <= 7) {
        return true;
    }
    if (row == 6 && col >= 9 && col <= 14) {
        return true;
    }
    return false;
}

double a_heuristic(std::size_t from, std::size_t to) {
    const auto dr = static_cast<long long>(a_row(from)) - static_cast<long long>(a_row(to));
    const auto dc = static_cast<long long>(a_col(from)) - static_cast<long long>(a_col(to));
    return static_cast<double>(std::llabs(dr) + std::llabs(dc));
}

Point a_position(std::size_t vertex) {
    return {kAMargin + kACell * static_cast<double>(a_col(vertex)) + kACell / 2.0,
            kAMargin + 26.0 + kACell * static_cast<double>(a_row(vertex)) + kACell / 2.0};
}

double a_width() { return 2.0 * kAMargin + kACell * static_cast<double>(kACols); }
double a_height() { return 2.0 * kAMargin + 26.0 + kACell * static_cast<double>(kARows) + 34.0; }

routing::Graph build_astar_grid(std::size_t& start, std::size_t& goal) {
    routing::Graph graph;
    for (std::size_t i = 0; i < kARows * kACols; ++i) {
        graph.add_vertex();
    }
    for (std::size_t row = 0; row < kARows; ++row) {
        for (std::size_t col = 0; col < kACols; ++col) {
            if (a_wall(row, col)) {
                continue;
            }
            const std::size_t from = a_id(row, col);
            if (col + 1 < kACols && !a_wall(row, col + 1)) {
                const std::size_t to = a_id(row, col + 1);
                graph.add_edge(from, to, 1.0);
                graph.add_edge(to, from, 1.0);
            }
            if (row + 1 < kARows && !a_wall(row + 1, col)) {
                const std::size_t to = a_id(row + 1, col);
                graph.add_edge(from, to, 1.0);
                graph.add_edge(to, from, 1.0);
            }
        }
    }
    start = a_id(0, 0);
    goal = a_id(kARows - 1, kACols - 1);
    return graph;
}

struct AStarFrame {
    std::size_t step;
    std::size_t current;
    std::vector<bool> closed;
    std::vector<double> g;
    std::size_t expanded;
};

struct AStarTrace {
    std::vector<AStarFrame> frames;
    std::vector<std::size_t> path;
    double cost = kInf;
};

AStarTrace trace_astar(const routing::Graph& graph, std::size_t start, std::size_t goal) {
    const std::size_t n = graph.vertex_count();
    AStarTrace trace;
    std::vector<double> g(n, kInf);
    std::vector<std::size_t> came_from(n, n);
    std::vector<bool> closed(n, false);

    using Node = std::tuple<double, std::size_t, double>;  // f, вершина, g
    std::priority_queue<Node, std::vector<Node>, std::greater<>> open;

    g[start] = 0.0;
    open.push({a_heuristic(start, goal), start, 0.0});
    std::size_t expanded = 0;

    while (!open.empty()) {
        const auto [f, vertex, queued_g] = open.top();
        open.pop();
        (void)f;
        if (closed[vertex] || queued_g > g[vertex] + 1e-9) {
            continue;
        }
        closed[vertex] = true;
        ++expanded;

        if (vertex == goal) {
            trace.frames.push_back({trace.frames.size() + 1, vertex, closed, g, expanded});
            break;
        }

        for (const auto& edge : graph.get_neighbors(vertex)) {
            if (closed[edge.to]) {
                continue;
            }
            const double tentative = g[vertex] + edge.weight;
            if (tentative < g[edge.to] - 1e-12) {
                g[edge.to] = tentative;
                came_from[edge.to] = vertex;
                open.push({tentative + a_heuristic(edge.to, goal), edge.to, tentative});
            }
        }

        trace.frames.push_back({trace.frames.size() + 1, vertex, closed, g, expanded});
    }

    if (closed[goal] && std::isfinite(g[goal])) {
        trace.cost = g[goal];
        for (std::size_t vertex = goal; vertex != n; vertex = came_from[vertex]) {
            trace.path.push_back(vertex);
            if (vertex == start) {
                break;
            }
        }
        std::reverse(trace.path.begin(), trace.path.end());
        if (trace.path.empty() || trace.path.front() != start) {
            trace.path.clear();
        }
    }
    return trace;
}

// Путь проверяется по рёбрам графа: расстояния могут совпасть, а маршрут —
// разойтись, и тогда кадр показал бы правдоподобную ложь.
bool astar_path_is_valid(const routing::Graph& graph, const std::vector<std::size_t>& path,
                         std::size_t start, std::size_t goal, double cost) {
    if (path.empty() || path.front() != start || path.back() != goal) {
        return false;
    }
    double sum = 0.0;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        const auto weight = graph.get_edge_weight(path[i], path[i + 1]);
        if (!weight) {
            return false;
        }
        sum += *weight;
    }
    return close_enough(sum, cost);
}

void render_astar_frame(Canvas& canvas, const AStarFrame& frame, const std::vector<std::size_t>& path,
                        double path_cost, std::size_t total_steps) {
    // Сетка: сначала стены, потом рёбра свободных клеток.
    for (std::size_t row = 0; row < kARows; ++row) {
        for (std::size_t col = 0; col < kACols; ++col) {
            if (!a_wall(row, col)) {
                continue;
            }
            canvas.rect(kAMargin + kACell * static_cast<double>(col),
                        kAMargin + 26.0 + kACell * static_cast<double>(row), kACell, kACell,
                        "#30363d");
        }
    }
    for (std::size_t row = 0; row < kARows; ++row) {
        for (std::size_t col = 0; col < kACols; ++col) {
            if (a_wall(row, col)) {
                continue;
            }
            const std::size_t from = a_id(row, col);
            if (col + 1 < kACols && !a_wall(row, col + 1)) {
                canvas.thick_line(a_position(from), a_position(a_id(row, col + 1)), "#21262d", 2.0);
            }
            if (row + 1 < kARows && !a_wall(row + 1, col)) {
                canvas.thick_line(a_position(from), a_position(a_id(row + 1, col)), "#21262d", 2.0);
            }
        }
    }

    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        canvas.thick_line(a_position(path[i]), a_position(path[i + 1]), "#3fb950", 7.0);
    }

    for (std::size_t vertex = 0; vertex < frame.g.size(); ++vertex) {
        if (a_wall(a_row(vertex), a_col(vertex))) {
            continue;
        }
        const Point point = a_position(vertex);
        const bool done = frame.closed[vertex];
        const bool frontier = !done && std::isfinite(frame.g[vertex]);
        const bool current = vertex == frame.current;

        if (current) {
            canvas.circle(point.x, point.y, kARadius + 4.0, "#f85149");
        }
        const char* fill = done ? "#1f6f3f" : (frontier ? "#9e6a03" : "#21262d");
        canvas.circle(point.x, point.y, kARadius, fill);

        if (std::isfinite(frame.g[vertex])) {
            canvas.text(point.x, point.y + 3.5, trace_svg::number(frame.g[vertex], 0), 10.0,
                        "#e6edf3");
        }
    }

    const std::size_t start_vertex = 0;
    const std::size_t goal_vertex = kARows * kACols - 1;
    canvas.text(a_position(start_vertex).x, a_position(start_vertex).y + 4.0, "S", 12.0, "#ffffff",
                "middle", true);
    canvas.text(a_position(goal_vertex).x, a_position(goal_vertex).y + 4.0, "G", 12.0, "#ffffff",
                "middle", true);

    std::ostringstream title;
    if (path.empty()) {
        title << "A* - step " << frame.step << "/" << total_steps;
    } else {
        title << "A* - done, path cost " << trace_svg::number(path_cost, 1) << ", expanded "
              << frame.expanded;
    }
    canvas.text(kAMargin, 28.0, title.str(), 16.0, "#e6edf3", "start");

    const double legend_y = a_height() - 16.0;
    legend_entry(canvas, kAMargin + 7.0, legend_y, "#1f6f3f", "closed");
    legend_entry(canvas, kAMargin + 115.0, legend_y, "#9e6a03", "frontier");
    legend_entry(canvas, kAMargin + 225.0, legend_y, "#21262d", "unreached");
    legend_entry(canvas, kAMargin + 340.0, legend_y, "#30363d", "wall");
    legend_entry(canvas, kAMargin + 430.0, legend_y, "#f85149", "current");
}

bool run_astar(const std::filesystem::path& dir, std::string& error) {
    std::size_t start = 0;
    std::size_t goal = 0;
    const routing::Graph graph = build_astar_grid(start, goal);
    const AStarTrace trace = trace_astar(graph, start, goal);

    if (trace.path.empty()) {
        error = "A*: путь не найден";
        return false;
    }
    const auto expected = graph.dijkstra(start);
    if (!close_enough(trace.cost, expected[goal])) {
        error = "A*: стоимость пути разошлась с Graph::dijkstra";
        return false;
    }
    const auto library_path = graph.a_star(start, goal, a_heuristic);
    if (library_path.empty() || library_path.front() != start || library_path.back() != goal) {
        error = "A*: Graph::a_star вернул непустой путь с другими концами";
        return false;
    }
    double library_cost = 0.0;
    for (std::size_t i = 0; i + 1 < library_path.size(); ++i) {
        const auto weight = graph.get_edge_weight(library_path[i], library_path[i + 1]);
        if (!weight) {
            error = "A*: в пути Graph::a_star есть ребро, которого нет в графе";
            return false;
        }
        library_cost += *weight;
    }
    if (!close_enough(library_cost, trace.cost)) {
        error = "A*: библиотека и трассировка нашли пути разной стоимости";
        return false;
    }
    if (!astar_path_is_valid(graph, trace.path, start, goal, trace.cost)) {
        error = "A*: реконструированный путь не совпадает с рёбрами графа";
        return false;
    }

    const double width = a_width();
    const double height = a_height();
    std::size_t written = 0;
    for (const auto& frame : trace.frames) {
        if (!write_frame(dir, written++, width, height, [&](Canvas& canvas) {
                render_astar_frame(canvas, frame, {}, trace.cost, trace.frames.size());
            })) {
            error = "A*: не удалось записать кадр";
            return false;
        }
    }
    AStarFrame final_frame = trace.frames.back();
    final_frame.step = trace.frames.size();
    final_frame.current = final_frame.closed.size();
    if (!write_frame(dir, written, width, height, [&](Canvas& canvas) {
            render_astar_frame(canvas, final_frame, trace.path, trace.cost, trace.frames.size());
        })) {
        error = "A*: не удалось записать финальный кадр";
        return false;
    }
    std::cout << "astar: frames " << written + 1 << ", path cost "
              << trace_svg::number(trace.cost, 1) << "\n";
    return true;
}

// ---------------------------------------------------------------------------
// Bellman-Ford: маленький граф с отрицательными рёбрами (без отрицательного
// цикла), по кадру на раунд релаксации.
// ---------------------------------------------------------------------------

struct WeightedEdge {
    std::size_t from;
    std::size_t to;
    double weight;
};

constexpr double kBFWidth = 860.0;
constexpr double kBFHeight = 540.0;
constexpr double kBFRadius = 24.0;

const std::vector<Point>& bf_positions() {
    static const std::vector<Point> positions = {
        {70.0, 270.0}, {280.0, 120.0}, {300.0, 420.0}, {520.0, 340.0}, {770.0, 120.0}};
    return positions;
}

// Классический пример (CLRS, рис. 24.4): отрицательные рёбра, но без цикла
// отрицательного веса, поэтому расстояния действительно кратчайшие.
const std::vector<WeightedEdge>& bf_edges() {
    static const std::vector<WeightedEdge> edges = {
        {0, 1, 6.0}, {0, 2, 7.0},  {1, 2, 8.0},  {1, 3, 5.0}, {1, 4, -4.0},
        {2, 3, -3.0}, {2, 4, 9.0}, {3, 1, -2.0}, {4, 0, 2.0}, {4, 3, 7.0}};
    return edges;
}

struct BellmanFrame {
    std::size_t step;
    std::size_t round;
    std::vector<double> distances;
    std::vector<std::size_t> improved_edges;
    bool final_frame;
};

struct BellmanTrace {
    std::vector<BellmanFrame> frames;
    std::size_t rounds = 0;
    // Последний раунд, в котором были улучшения: именно на нём алгоритм
    // фактически сошёлся, хотя по учебнику разрешено n-1 раундов.
    std::size_t converged_round = 0;
};

BellmanTrace trace_bellman_ford(const routing::Graph& graph,
                                const std::vector<WeightedEdge>& edges, std::size_t source) {
    const std::size_t n = graph.vertex_count();
    BellmanTrace trace;

    std::vector<double> distances(n, kInf);
    distances[source] = 0.0;
    trace.frames.push_back({1, 0, distances, {}, false});

    for (std::size_t round = 1; round < n; ++round) {
        std::vector<std::size_t> improved;
        for (std::size_t i = 0; i < edges.size(); ++i) {
            const auto& edge = edges[i];
            if (!std::isfinite(distances[edge.from])) {
                continue;
            }
            const double candidate = distances[edge.from] + edge.weight;
            if (candidate < distances[edge.to] - 1e-12) {
                distances[edge.to] = candidate;
                improved.push_back(i);
            }
        }
        trace.rounds = round;
        if (!improved.empty()) {
            trace.converged_round = round;
        }
        trace.frames.push_back({trace.frames.size() + 1, round, distances, improved, false});
    }
    trace.frames.push_back({trace.frames.size() + 1, trace.rounds, distances, {}, true});
    return trace;
}

void render_bellman_frame(Canvas& canvas, const BellmanFrame& frame, std::size_t converged_round) {
    const auto& edges = bf_edges();
    const auto& positions = bf_positions();

    std::vector<bool> improved_node(positions.size(), false);
    for (const std::size_t index : frame.improved_edges) {
        improved_node[edges[index].to] = true;
    }

    for (std::size_t i = 0; i < edges.size(); ++i) {
        const auto& edge = edges[i];
        const bool improved =
            std::find(frame.improved_edges.begin(), frame.improved_edges.end(), i) !=
            frame.improved_edges.end();
        const char* color = improved ? "#3fb950" : (edge.weight < 0.0 ? "#f85149" : "#30363d");
        const double thickness = improved ? 5.0 : 3.0;
        canvas.arrow(positions[edge.from], positions[edge.to], color, thickness, 11.0);

        // Подпись веса смещаем по нормали: у встречных рёбер она уходит на
        // разные стороны и не наезжает друг на друга.
        const Point& a = positions[edge.from];
        const Point& b = positions[edge.to];
        const double dx = b.x - a.x;
        const double dy = b.y - a.y;
        const double length = std::hypot(dx, dy);
        const Point middle{(a.x + b.x) / 2.0 - dy / length * 13.0,
                           (a.y + b.y) / 2.0 + dx / length * 13.0};
        canvas.rect(middle.x - 11.0, middle.y - 9.0, 22.0, 14.0, "#0d1117");
        canvas.text(middle.x, middle.y + 2.0, trace_svg::number(edge.weight, 0), 12.0, color);
    }

    for (std::size_t vertex = 0; vertex < positions.size(); ++vertex) {
        const Point& point = positions[vertex];
        const bool reached = std::isfinite(frame.distances[vertex]);
        const char* fill = improved_node[vertex] ? "#9e6a03"
                                                  : (vertex == 0 ? "#1f6feb"
                                                                 : (reached ? "#1f6f3f" : "#21262d"));
        canvas.circle(point.x, point.y, kBFRadius, fill);
        canvas.text(point.x, point.y + 5.0, std::to_string(vertex), 15.0, "#ffffff", "middle",
                    true);
        const std::string label =
            "d=" + (std::isfinite(frame.distances[vertex])
                        ? trace_svg::number(frame.distances[vertex], 0)
                        : std::string("inf"));
        canvas.text(point.x, point.y + kBFRadius + 18.0, label, 12.0, "#e6edf3");
    }

    std::ostringstream title;
    if (frame.final_frame) {
        if (converged_round == 0) {
            title << "Bellman-Ford - converged immediately, no negative cycle";
        } else {
            title << "Bellman-Ford - converged in " << converged_round
                  << " rounds, no negative cycle";
        }
    } else if (frame.round == 0) {
        title << "Bellman-Ford - initial distances, relaxations improve edges each round";
    } else {
        title << "Bellman-Ford - round " << frame.round
              << ", relaxations improved: " << frame.improved_edges.size();
    }
    canvas.text(24.0, 30.0, title.str(), 16.0, "#e6edf3", "start");

    const double legend_y = kBFHeight - 18.0;
    legend_entry(canvas, 31.0, legend_y, "#f85149", "negative edge");
    legend_entry(canvas, 160.0, legend_y, "#3fb950", "improved now");
    legend_entry(canvas, 300.0, legend_y, "#1f6feb", "source");
    legend_entry(canvas, 390.0, legend_y, "#1f6f3f", "reached");
}

bool run_bellman_ford(const std::filesystem::path& dir, std::string& error) {
    routing::Graph graph;
    const std::size_t n = bf_positions().size();
    for (std::size_t i = 0; i < n; ++i) {
        graph.add_vertex();
    }
    for (const auto& edge : bf_edges()) {
        graph.add_edge(edge.from, edge.to, edge.weight);
    }

    const auto [expected, has_cycle] = graph.bellman_ford(0);
    if (has_cycle) {
        error = "Bellman-Ford: в демонстрационном графе оказался отрицательный цикл";
        return false;
    }

    const BellmanTrace trace = trace_bellman_ford(graph, bf_edges(), 0);
    if (!vectors_match(trace.frames.back().distances, expected)) {
        error = "Bellman-Ford: трассировка разошлась с Graph::bellman_ford";
        return false;
    }

    std::size_t written = 0;
    for (const auto& frame : trace.frames) {
        if (!write_frame(dir, written++, kBFWidth, kBFHeight, [&](Canvas& canvas) {
                render_bellman_frame(canvas, frame, trace.converged_round);
            })) {
            error = "Bellman-Ford: не удалось записать кадр";
            return false;
        }
    }
    std::cout << "bellman-ford: frames " << written << "\n";
    return true;
}

// ---------------------------------------------------------------------------
// Floyd-Warshall: анимация матрицы D^(k) по шагам внешнего цикла.
// ---------------------------------------------------------------------------

constexpr std::size_t kFWSize = 7;
constexpr double kFWCell = 72.0;
constexpr double kFWLeft = 46.0;
constexpr double kFWTop = 62.0;

const std::vector<WeightedEdge>& fw_edges() {
    static const std::vector<WeightedEdge> edges = {
        {0, 1, 4.0},  {0, 2, 1.0},  {1, 3, 1.0},  {2, 1, 2.0}, {2, 3, 5.0}, {2, 5, 7.0},
        {3, 4, -2.0}, {3, 5, 2.0},  {4, 5, 3.0},  {4, 6, 1.0}, {5, 0, 1.0}, {6, 3, 2.0}};
    return edges;
}

double fw_width() { return kFWLeft + kFWCell * static_cast<double>(kFWSize) + 24.0; }
double fw_height() { return kFWTop + kFWCell * static_cast<double>(kFWSize) + 46.0; }

struct FloydFrame {
    std::size_t step;
    std::size_t k;  // kFWSize означает «ещё не начинали»
    std::vector<std::vector<double>> distances;
    std::vector<std::pair<std::size_t, std::size_t>> updated;
    bool final_frame;
};

struct FloydTrace {
    std::vector<FloydFrame> frames;
};

FloydTrace trace_floyd_warshall(const routing::Graph& graph,
                                const std::vector<WeightedEdge>& edges) {
    const std::size_t n = graph.vertex_count();
    FloydTrace trace;
    std::vector<std::vector<double>> distances(n, std::vector<double>(n, kInf));
    for (std::size_t i = 0; i < n; ++i) {
        distances[i][i] = 0.0;
    }
    for (const auto& edge : edges) {
        distances[edge.from][edge.to] = std::min(distances[edge.from][edge.to], edge.weight);
    }
    trace.frames.push_back({1, n, distances, {}, false});

    for (std::size_t k = 0; k < n; ++k) {
        std::vector<std::pair<std::size_t, std::size_t>> updated;
        for (std::size_t i = 0; i < n; ++i) {
            if (!std::isfinite(distances[i][k])) {
                continue;
            }
            for (std::size_t j = 0; j < n; ++j) {
                if (!std::isfinite(distances[k][j])) {
                    continue;
                }
                const double candidate = distances[i][k] + distances[k][j];
                if (candidate < distances[i][j] - 1e-12) {
                    distances[i][j] = candidate;
                    updated.emplace_back(i, j);
                }
            }
        }
        trace.frames.push_back({trace.frames.size() + 1, k, distances, std::move(updated), false});
    }
    trace.frames.push_back(
        {trace.frames.size() + 1, n, distances, {}, true});
    return trace;
}

void render_floyd_frame(Canvas& canvas, const FloydFrame& frame) {
    const std::size_t n = frame.distances.size();

    // Шапка: подсветка текущего k и подписи индексов.
    for (std::size_t i = 0; i < n; ++i) {
        const double x = kFWLeft + kFWCell * static_cast<double>(i);
        if (i == frame.k) {
            canvas.rect(x, kFWTop - 26.0, kFWCell, 22.0, "#9e6a03");
            canvas.rect(kFWLeft - 40.0, kFWTop + kFWCell * static_cast<double>(i), 22.0, kFWCell,
                        "#9e6a03");
        }
        canvas.text(x + kFWCell / 2.0, kFWTop - 10.0, std::to_string(i), 13.0, "#e6edf3");
        canvas.text(kFWLeft - 29.0, kFWTop + kFWCell * static_cast<double>(i) + kFWCell / 2.0 + 4.0,
                    std::to_string(i), 13.0, "#e6edf3");
    }

    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            const double x = kFWLeft + kFWCell * static_cast<double>(j);
            const double y = kFWTop + kFWCell * static_cast<double>(i);
            const double value = frame.distances[i][j];
            const bool changed = std::find(frame.updated.begin(), frame.updated.end(),
                                           std::make_pair(i, j)) != frame.updated.end();

            const char* fill = "#1f3a5f";
            if (!std::isfinite(value)) {
                fill = "#161b22";
            } else if (i == j) {
                fill = "#1f6f3f";
            } else if (value < 0.0) {
                fill = "#6e2b2b";
            }
            if (changed) {
                fill = "#9e6a03";
            }

            // Зазор между клетками рисуем полотном: stroke ненадёжен.
            canvas.rect(x + 1.0, y + 1.0, kFWCell - 2.0, kFWCell - 2.0, fill);
            const std::string label = std::isfinite(value)
                                          ? trace_svg::number(value, 0)
                                          : std::string("inf");
            canvas.text(x + kFWCell / 2.0, y + kFWCell / 2.0 + 5.0, label, 14.0,
                        std::isfinite(value) ? "#e6edf3" : "#6e7681");
        }
    }

    std::ostringstream title;
    if (frame.final_frame) {
        title << "Floyd-Warshall - done, all-pairs shortest paths";
    } else if (frame.k >= n) {
        title << "Floyd-Warshall - initial matrix";
    } else {
        title << "Floyd-Warshall - k = " << frame.k << ", updated cells: " << frame.updated.size();
    }
    canvas.text(24.0, 30.0, title.str(), 16.0, "#e6edf3", "start");

    const double legend_y = fw_height() - 16.0;
    legend_entry(canvas, 31.0, legend_y, "#1f6f3f", "diagonal");
    legend_entry(canvas, 125.0, legend_y, "#1f3a5f", "finite");
    legend_entry(canvas, 215.0, legend_y, "#6e2b2b", "negative");
    legend_entry(canvas, 315.0, legend_y, "#161b22", "inf");
    legend_entry(canvas, 390.0, legend_y, "#9e6a03", "updated");
}

bool run_floyd_warshall(const std::filesystem::path& dir, std::string& error) {
    routing::Graph graph;
    for (std::size_t i = 0; i < kFWSize; ++i) {
        graph.add_vertex();
    }
    for (const auto& edge : fw_edges()) {
        graph.add_edge(edge.from, edge.to, edge.weight);
    }

    // При отрицательном цикле матрица перестаёт быть матрицей кратчайших
    // расстояний; кадр «all-pairs shortest paths» тогда был бы ложью.
    if (graph.has_negative_cycle()) {
        error = "Floyd-Warshall: демонстрационный граф содержит отрицательный цикл";
        return false;
    }

    const auto expected = graph.floyd_warshall();
    const FloydTrace trace = trace_floyd_warshall(graph, fw_edges());
    const auto& result = trace.frames.back().distances;
    if (result.size() != expected.size()) {
        error = "Floyd-Warshall: размер матрицы разошёлся с библиотекой";
        return false;
    }
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (!vectors_match(result[i], expected[i])) {
            error = "Floyd-Warshall: строка " + std::to_string(i) +
                    " разошлась с Graph::floyd_warshall";
            return false;
        }
    }

    std::size_t written = 0;
    for (const auto& frame : trace.frames) {
        if (!write_frame(dir, written++, fw_width(), fw_height(), [&](Canvas& canvas) {
                render_floyd_frame(canvas, frame);
            })) {
            error = "Floyd-Warshall: не удалось записать кадр";
            return false;
        }
    }
    std::cout << "floyd-warshall: frames " << written << "\n";
    return true;
}

// ---------------------------------------------------------------------------
// CLI
// ---------------------------------------------------------------------------

using Runner = bool (*)(const std::filesystem::path&, std::string&);

bool run_one(const std::string& name, const std::filesystem::path& out, bool auto_cleanup) {
    Runner runner = nullptr;
    if (name == "astar") {
        runner = run_astar;
    } else if (name == "bellman-ford") {
        runner = run_bellman_ford;
    } else if (name == "floyd-warshall") {
        runner = run_floyd_warshall;
    } else {
        std::cerr << "trace_algorithms: неизвестный алгоритм: " << name << "\n";
        return false;
    }

    std::string error;
    if (!prepare_dir(out, error)) {
        std::cerr << "trace_algorithms: " << error << "\n";
        return false;
    }
    if (!runner(out, error)) {
        // При ошибке кадры не удаляем: по ним видно, на каком шаге разошлось.
        std::cerr << "trace_algorithms: " << error << " (кадры сохранены: " << out << ")\n";
        return false;
    }

    if (auto_cleanup) {
        std::error_code code;
        std::filesystem::remove_all(out, code);
    } else {
        std::cout << name << ": frames -> " << out << "\n";
    }
    return true;
}

void print_usage() {
    std::cout << "Использование: trace_algorithms --algo <astar|bellman-ford|"
                 "floyd-warshall|all> [--out DIR]\n"
                 "  --out DIR  каталог для SVG-кадров (по умолчанию временный)\n"
                 "  --algo all прогнать все три трассировки (для ctest)\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::string algorithm = "all";
    std::optional<std::filesystem::path> out;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--algo" && i + 1 < argc) {
            algorithm = argv[++i];
        } else if (arg == "--out" && i + 1 < argc) {
            out = std::filesystem::path(argv[++i]);
        } else if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        } else {
            std::cerr << "trace_algorithms: неизвестный аргумент: " << arg << "\n";
            print_usage();
            return 2;
        }
    }

    if (algorithm == "all") {
        if (out.has_value()) {
            std::cerr << "trace_algorithms: с --algo all используйте отдельные каталоги\n";
            return 2;
        }
        for (const std::string name : {"astar", "bellman-ford", "floyd-warshall"}) {
            if (!run_one(name, unique_dir(name), true)) {
                return 1;
            }
        }
        return 0;
    }

    if (out.has_value()) {
        return run_one(algorithm, *out, false) ? 0 : 1;
    }
    return run_one(algorithm, unique_dir(algorithm), true) ? 0 : 1;
}
