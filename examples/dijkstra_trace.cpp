// Headless-визуализация Дейкстры: кадры SVG без GUI и внешних зависимостей.
//
// Пошаговый обход считается здесь же, чтобы снимать состояние между шагами:
// публичный API библиотеки не отдаёт трассировку. При этом итоговые расстояния
// сверяются с Graph::dijkstra, поэтому картинка не может разойтись с библиотекой
// (при расхождении пример завершается с кодом 1 и молча не врёт).
//
// Использование: dijkstra_trace [каталог-для-кадров]

#include <GraphBaseTool/graph.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <queue>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t kCols = 12;
constexpr std::size_t kRows = 8;
constexpr double kCell = 64.0;
constexpr double kMargin = 40.0;
constexpr double kRadius = 19.0;
constexpr double kInf = std::numeric_limits<double>::infinity();

struct Point {
    double x;
    double y;
};

struct Frame {
    std::size_t step;
    std::size_t current;
    std::vector<bool> finalized;
    std::vector<double> distances;
};

struct Trace {
    std::vector<Frame> frames;
    std::vector<double> distances;
    std::vector<std::size_t> path;
    double path_cost = kInf;
};

std::size_t index_of(std::size_t x, std::size_t y) { return y * kCols + x; }

// Детерминированные «пробки»: путь заметно изгибается, но остаётся коротким.
double edge_weight(std::size_t x, std::size_t y) {
    return 1.0 + static_cast<double>((x * 3 + y * 5) % 4) * 0.6;
}

Point position_of(std::size_t vertex) {
    const std::size_t x = vertex % kCols;
    const std::size_t y = vertex / kCols;
    return {kMargin + kCell * static_cast<double>(x) + kCell / 2.0,
            kMargin + kCell * static_cast<double>(y) + kCell / 2.0};
}

double canvas_width() { return 2.0 * kMargin + kCell * static_cast<double>(kCols); }

double canvas_height() { return 2.0 * kMargin + kCell * static_cast<double>(kRows) + 48.0; }

routing::Graph make_grid(std::size_t& start, std::size_t& goal) {
    routing::Graph graph;
    for (std::size_t i = 0; i < kCols * kRows; ++i) {
        graph.add_vertex();
    }

    for (std::size_t y = 0; y < kRows; ++y) {
        for (std::size_t x = 0; x < kCols; ++x) {
            const std::size_t from = index_of(x, y);
            if (x + 1 < kCols) {
                const std::size_t to = index_of(x + 1, y);
                graph.add_edge(from, to, edge_weight(x + 1, y));
                graph.add_edge(to, from, edge_weight(x, y));
            }
            if (y + 1 < kRows) {
                const std::size_t to = index_of(x, y + 1);
                graph.add_edge(from, to, edge_weight(x, y + 1));
                graph.add_edge(to, from, edge_weight(x, y));
            }
        }
    }

    start = index_of(0, 0);
    goal = index_of(kCols - 1, kRows - 1);
    return graph;
}

Trace trace_dijkstra(const routing::Graph& graph, std::size_t start, std::size_t goal) {
    const std::size_t n = graph.vertex_count();
    Trace trace;
    trace.distances.assign(n, kInf);

    std::vector<std::size_t> came_from(n, n);
    std::vector<bool> finalized(n, false);

    using Node = std::pair<double, std::size_t>;
    std::priority_queue<Node, std::vector<Node>, std::greater<>> queue;

    trace.distances[start] = 0.0;
    queue.push({0.0, start});

    while (!queue.empty()) {
        const auto [distance, vertex] = queue.top();
        queue.pop();
        if (finalized[vertex] || distance > trace.distances[vertex]) {
            continue;
        }
        finalized[vertex] = true;

        for (const auto& edge : graph.get_neighbors(vertex)) {
            const double candidate = distance + edge.weight;
            if (candidate < trace.distances[edge.to]) {
                trace.distances[edge.to] = candidate;
                came_from[edge.to] = vertex;
                queue.push({candidate, edge.to});
            }
        }

        // Снимок после релаксации: следующий кадр показывает уже обновлённый фронт.
        trace.frames.push_back(
            {trace.frames.size() + 1, vertex, finalized, trace.distances});
    }

    if (std::isfinite(trace.distances[goal])) {
        for (std::size_t vertex = goal; vertex != n; vertex = came_from[vertex]) {
            trace.path.push_back(vertex);
        }
        std::reverse(trace.path.begin(), trace.path.end());
        trace.path_cost = trace.distances[goal];
    }
    return trace;
}

std::string format_distance(double value) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(1) << value;
    return out.str();
}

// Внутренний SVG-рендер ImageMagick (он же используется для GIF) игнорирует
// stroke у <line>: рёбра превращаются в тонкие чёрные линии. Все рёбра сетки
// осевые, поэтому рисуем их залитыми прямоугольниками — и в браузере, и в GIF
// результат одинаковый.
void draw_segment(std::ostream& out, const Point& from, const Point& to, const char* color,
                  double thickness) {
    const double left = std::min(from.x, to.x) - thickness / 2.0;
    const double top = std::min(from.y, to.y) - thickness / 2.0;
    const double width = std::abs(from.x - to.x) + thickness;
    const double height = std::abs(from.y - to.y) + thickness;
    out << "<rect x=\"" << left << "\" y=\"" << top << "\" width=\"" << width << "\" height=\""
        << height << "\" fill=\"" << color << "\"/>\n";
}

void draw_vertex(std::ostream& out, std::size_t vertex, const Frame& frame) {
    const Point point = position_of(vertex);
    const bool done = frame.finalized[vertex];
    const bool frontier = !done && std::isfinite(frame.distances[vertex]);
    const bool current = vertex == frame.current;

    // Внутренний SVG-рендер ImageMagick игнорирует stroke у залитых фигур,
    // поэтому «текущую» вершину подсвечиваем отдельным внешним кругом.
    if (current) {
        out << "<circle cx=\"" << point.x << "\" cy=\"" << point.y << "\" r=\"" << kRadius + 5
            << "\" fill=\"#f85149\"/>\n";
    }

    const char* fill = done ? "#1f6f3f" : (frontier ? "#9e6a03" : "#21262d");
    out << "<circle cx=\"" << point.x << "\" cy=\"" << point.y << "\" r=\"" << kRadius
        << "\" fill=\"" << fill << "\" stroke=\"#30363d\" stroke-width=\"2\"/>\n";

    if (std::isfinite(frame.distances[vertex])) {
        // Подпись рисуем на фоне цвета полотна: иначе путь/рёбра, идущие через
        // центр вершины, снижают контраст цифр.
        const std::string text = format_distance(frame.distances[vertex]);
        const double text_width = 6.2 * static_cast<double>(text.size()) + 6.0;
        const double baseline = point.y + kRadius + 14.0;
        out << "<rect x=\"" << point.x - text_width / 2.0 << "\" y=\"" << baseline - 11.0
            << "\" width=\"" << text_width << "\" height=\"13\" fill=\"#0d1117\"/>\n";
        out << "<text x=\"" << point.x << "\" y=\"" << baseline
            << "\" font-family=\"DejaVu Sans, sans-serif\" font-size=\"11\" fill=\"#8b949e\""
            << " text-anchor=\"middle\">" << text << "</text>\n";
    }
}

void draw_label(std::ostream& out, const Point& point, const char* text) {
    out << "<text x=\"" << point.x << "\" y=\"" << point.y + 4
        << "\" font-family=\"DejaVu Sans, sans-serif\" font-size=\"12\" font-weight=\"bold\""
        << " fill=\"#e6edf3\" text-anchor=\"middle\">" << text << "</text>\n";
}

void draw_legend_entry(std::ostream& out, double x, const char* color, const char* label) {
    out << "<circle cx=\"" << x << "\" cy=\"" << canvas_height() - 26
        << "\" r=\"7\" fill=\"" << color << "\"/>\n";
    out << "<text x=\"" << x + 14 << "\" y=\"" << canvas_height() - 22
        << "\" font-family=\"DejaVu Sans, sans-serif\" font-size=\"12\" fill=\"#8b949e\">"
        << label << "</text>\n";
}

void render_frame(std::ostream& out, const std::vector<routing::Edge>& edges,
                  const Frame& frame, const std::vector<std::size_t>& path,
                  std::size_t total_steps, double path_cost) {
    const double width = canvas_width();
    const double height = canvas_height();
    const std::size_t finalized =
        static_cast<std::size_t>(std::count(frame.finalized.begin(), frame.finalized.end(), true));

    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << width << "\" height=\""
        << height << "\" viewBox=\"0 0 " << width << " " << height << "\">\n";
    out << "<rect width=\"100%\" height=\"100%\" fill=\"#0d1117\"/>\n";

    for (const auto& edge : edges) {
        draw_segment(out, position_of(edge.from), position_of(edge.to), "#21262d", 2.0);
    }

    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        draw_segment(out, position_of(path[i]), position_of(path[i + 1]), "#3fb950", 7.0);
    }

    for (std::size_t vertex = 0; vertex < frame.finalized.size(); ++vertex) {
        draw_vertex(out, vertex, frame);
    }

    draw_label(out, position_of(0), "S");
    draw_label(out, position_of(kCols * kRows - 1), "G");

    out << "<text x=\"" << kMargin << "\" y=\"26\""
        << " font-family=\"DejaVu Sans, sans-serif\" font-size=\"16\" fill=\"#e6edf3\">";
    if (path.empty()) {
        out << "Dijkstra - step " << frame.step << "/" << total_steps << ", finalized "
            << finalized;
    } else {
        out << "Dijkstra - done, path cost " << format_distance(path_cost) << ", finalized "
            << finalized;
    }
    out << "</text>\n";

    draw_legend_entry(out, kMargin + 7, "#1f6f3f", "finalized");
    draw_legend_entry(out, kMargin + 110, "#9e6a03", "frontier");
    draw_legend_entry(out, kMargin + 205, "#21262d", "unreached");
    draw_legend_entry(out, kMargin + 315, "#f85149", "current");

    out << "</svg>\n";
}

bool distances_match(const std::vector<double>& left, const std::vector<double>& right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        // NaN не должен считаться совпадением: сравнение с ним всегда false,
        // и без отдельной проверки NaN «прошёл» бы мимо обеих веток.
        if (std::isnan(left[i]) || std::isnan(right[i])) {
            return false;
        }
        const bool left_inf = std::isinf(left[i]);
        const bool right_inf = std::isinf(right[i]);
        if (left_inf || right_inf) {
            if (left_inf != right_inf) {
                return false;
            }
            continue;
        }
        if (std::abs(left[i] - right[i]) > 1e-9) {
            return false;
        }
    }
    return true;
}

// Путь проверяется по рёбрам графа: расстояния могут совпасть, а маршрут —
// разойтись, и тогда картинка показала бы правдоподобную ложь.
bool path_is_valid(const routing::Graph& graph, const std::vector<std::size_t>& path,
                   std::size_t start, std::size_t goal, double path_cost) {
    if (path.empty() || path.front() != start || path.back() != goal) {
        return false;
    }
    double sum = 0.0;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        const auto weight = graph.get_edge_weight(path[i], path[i + 1]);
        if (!weight.has_value()) {
            return false;
        }
        sum += *weight;
    }
    return std::abs(sum - path_cost) <= 1e-9;
}

std::filesystem::path default_out_dir() {
    // Уникальный подкаталог: параллельные запуски и ctest не затирают кадры
    // друг друга общим именем.
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    static std::random_device entropy;
    return std::filesystem::temp_directory_path() /
           ("graphbase-dijkstra-" + std::to_string(stamp) + "-" +
            std::to_string(entropy()));
}

}  // namespace

int main(int argc, char** argv) {
    const bool auto_dir = argc <= 1;
    const std::filesystem::path out_dir = auto_dir ? default_out_dir()
                                                   : std::filesystem::path(argv[1]);

    std::size_t start = 0;
    std::size_t goal = 0;
    const routing::Graph graph = make_grid(start, goal);

    std::vector<routing::Edge> edges;
    edges.reserve(graph.edge_count());
    for (std::size_t vertex = 0; vertex < graph.vertex_count(); ++vertex) {
        for (const auto& edge : graph.get_neighbors(vertex)) {
            edges.push_back(edge);
        }
    }

    const Trace trace = trace_dijkstra(graph, start, goal);

    // Картинка обязана совпадать с библиотекой: иначе пример врёт.
    // Проверяем и расстояния, и сам маршрут по рёбрам графа.
    if (!distances_match(trace.distances, graph.dijkstra(start))) {
        std::cerr << "dijkstra_trace: trace diverged from Graph::dijkstra\n";
        return 1;
    }
    if (trace.path.empty()) {
        std::cerr << "dijkstra_trace: goal is unreachable\n";
        return 1;
    }
    if (!path_is_valid(graph, trace.path, start, goal, trace.path_cost)) {
        std::cerr << "dijkstra_trace: reconstructed path is inconsistent\n";
        return 1;
    }

    std::error_code error;
    std::filesystem::create_directories(out_dir, error);
    if (error) {
        std::cerr << "dijkstra_trace: cannot create " << out_dir << ": " << error.message()
                  << "\n";
        return 1;
    }

    // Чистим только свои кадры: каталог мог быть передан пользователем.
    std::filesystem::directory_iterator entries(out_dir, error);
    if (error) {
        std::cerr << "dijkstra_trace: cannot read " << out_dir << ": " << error.message()
                  << "\n";
        return 1;
    }
    for (const auto& entry : entries) {
        const std::string name = entry.path().filename().string();
        if (entry.path().extension() == ".svg" && name.rfind("frame_", 0) == 0) {
            std::filesystem::remove(entry.path(), error);
        }
    }

    const auto write_frame = [&](std::size_t index, const Frame& frame,
                                 const std::vector<std::size_t>& path,
                                 double path_cost) -> bool {
        std::ostringstream file_name;
        file_name << "frame_" << std::setw(3) << std::setfill('0') << index << ".svg";
        std::ofstream out(out_dir / file_name.str());
        if (!out) {
            return false;
        }
        render_frame(out, edges, frame, path, trace.frames.size(), path_cost);
        out.flush();
        return static_cast<bool>(out);
    };

    std::size_t written = 0;
    for (const auto& frame : trace.frames) {
        if (!write_frame(written++, frame, {}, trace.path_cost)) {
            std::cerr << "dijkstra_trace: cannot write frame to " << out_dir << "\n";
            return 1;
        }
    }

    Frame final_frame = trace.frames.back();
    final_frame.step = trace.frames.size();
    final_frame.current = final_frame.finalized.size();  // никого не подсвечиваем
    if (!write_frame(written++, final_frame, trace.path, trace.path_cost)) {
        std::cerr << "dijkstra_trace: cannot write final frame to " << out_dir << "\n";
        return 1;
    }

    std::cout << "frames: " << written;
    if (auto_dir) {
        // Свой временный каталог за собой убираем: ctest не должен копить SVG.
        std::error_code cleanup_error;
        std::filesystem::remove_all(out_dir, cleanup_error);
        if (cleanup_error) {
            std::cout << " -> " << out_dir << " (удалить не удалось)";
        } else {
            std::cout << " (временный каталог удалён)";
        }
    } else {
        std::cout << " -> " << out_dir;
    }
    std::cout << "\n";
    std::cout << "path vertices: " << trace.path.size() << ", cost: "
              << format_distance(trace.path_cost) << "\n";
    return 0;
}
