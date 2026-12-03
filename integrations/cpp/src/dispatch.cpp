#include "dispatch.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace demo {
namespace {

std::string trim(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

[[noreturn]] void bad_line(const std::string& path, std::size_t line, const std::string& what) {
    throw std::invalid_argument(path + ":" + std::to_string(line) + ": " + what);
}

std::size_t parse_id(const std::string& text, const std::string& path, std::size_t line) {
    if (text.empty() || text.front() == '-') {
        bad_line(path, line, "vertex id must be a non-negative integer");
    }
    std::size_t pos = 0;
    unsigned long long value = 0;
    try {
        value = std::stoull(text, &pos);
    } catch (const std::exception&) {
        bad_line(path, line, "'" + text + "' is not a valid vertex id");
    }
    if (pos != text.size()) {
        bad_line(path, line, "'" + text + "' has trailing characters");
    }
    if constexpr (sizeof(unsigned long long) > sizeof(std::size_t)) {
        if (value > static_cast<unsigned long long>(std::numeric_limits<std::size_t>::max())) {
            bad_line(path, line, "vertex id is too large");
        }
    }
    return static_cast<std::size_t>(value);
}

double parse_coordinate(const std::string& text, const std::string& path, std::size_t line) {
    if (text.empty()) {
        bad_line(path, line, "empty coordinate");
    }
    std::size_t pos = 0;
    double value = 0.0;
    try {
        value = std::stod(text, &pos);
    } catch (const std::exception&) {
        bad_line(path, line, "'" + text + "' is not a number");
    }
    if (pos != text.size()) {
        bad_line(path, line, "'" + text + "' has trailing characters");
    }
    if (!std::isfinite(value)) {
        bad_line(path, line, "coordinate must be finite");
    }
    return value;
}

}  // namespace

CityMap CityMap::load(const std::string& dot_path, const std::string& coords_path) {
    CityMap map;
    map.graph_.load_from_dot(dot_path);

    std::ifstream file(coords_path);
    if (!file.is_open()) {
        throw std::runtime_error("could not open coordinates file: " + coords_path);
    }

    const std::size_t vertex_count = map.graph_.vertex_count();
    std::vector<std::optional<Intersection>> slots(vertex_count);

    std::string line;
    std::size_t line_number = 0;
    while (std::getline(file, line)) {
        ++line_number;
        const std::string row = trim(line);
        if (row.empty() || row.front() == '#') {
            continue;
        }

        // Четыре столбца: id,name,x_km,y_km. Имя может содержать пробелы,
        // поэтому координаты отрезаются с конца.
        const auto first = row.find(',');
        const auto second = row.find(',', first == std::string::npos ? 0 : first + 1);
        const auto last = row.rfind(',');
        if (first == std::string::npos || second == std::string::npos || last <= second) {
            bad_line(coords_path, line_number, "expected id,name,x_km,y_km");
        }

        const std::string id_text = trim(row.substr(0, first));
        if (id_text == "id") {
            continue;  // заголовок CSV
        }

        Intersection point;
        point.id = parse_id(id_text, coords_path, line_number);
        point.name = trim(row.substr(first + 1, second - first - 1));
        point.x_km = parse_coordinate(trim(row.substr(second + 1, last - second - 1)), coords_path,
                                      line_number);
        point.y_km = parse_coordinate(trim(row.substr(last + 1)), coords_path, line_number);

        if (point.name.empty()) {
            bad_line(coords_path, line_number, "intersection name must not be empty");
        }
        for (const char ch : point.name) {
            if (static_cast<unsigned char>(ch) < 0x20) {
                bad_line(coords_path, line_number, "intersection name contains a control character");
            }
        }
        if (point.id >= vertex_count) {
            bad_line(coords_path, line_number,
                     "vertex id " + std::to_string(point.id) + " is out of range for a graph of " +
                         std::to_string(vertex_count) + " vertices");
        }
        if (slots[point.id].has_value()) {
            bad_line(coords_path, line_number,
                     "duplicate coordinates for vertex " + std::to_string(point.id));
        }
        slots[point.id] = std::move(point);
    }
    if (file.bad()) {
        throw std::runtime_error("could not read coordinates file: " + coords_path);
    }

    map.intersections_.reserve(vertex_count);
    for (std::size_t id = 0; id < vertex_count; ++id) {
        if (!slots[id].has_value()) {
            throw std::invalid_argument("no coordinates for vertex " + std::to_string(id) + " in " +
                                        coords_path);
        }
        map.intersections_.push_back(std::move(*slots[id]));
    }

    // Максимальная скорость выводится из самих данных: dist_km / weight_min
    // по каждому ребру. Ребро нулевой длины скорость не задаёт и пропускается;
    // неконечные значения (экстремальные координаты) тоже, иначе в отчёт
    // попал бы inf и JSON перестал бы быть валидным.
    for (std::size_t from = 0; from < vertex_count; ++from) {
        for (const auto& edge : map.graph_.get_neighbors(from)) {
            if (!(edge.weight > 0.0)) {
                continue;
            }
            const double km = map.straight_line_km(from, edge.to);
            if (!std::isfinite(km) || !(km > 0.0)) {
                continue;
            }
            const double speed = km / edge.weight;
            if (!std::isfinite(speed)) {
                continue;
            }
            map.max_speed_ = std::max(map.max_speed_, speed);
        }
    }

    return map;
}

const Intersection& CityMap::intersection(std::size_t id) const {
    return intersections_.at(id);
}

double CityMap::straight_line_km(std::size_t from, std::size_t to) const {
    const Intersection& a = intersection(from);
    const Intersection& b = intersection(to);
    return std::hypot(a.x_km - b.x_km, a.y_km - b.y_km);
}

double CityMap::heuristic_minutes(std::size_t from, std::size_t to) const {
    // Без рёбер скорость неизвестна: эвристика вырождается в 0, и A* работает
    // как Dijkstra. Ноль допустим, бесконечность — нет: A* отклоняет
    // неконечную оценку, поэтому вырождаемся в 0 и здесь.
    if (!(max_speed_ > 0.0)) {
        return 0.0;
    }
    const double estimate = straight_line_km(from, to) / max_speed_;
    return std::isfinite(estimate) ? estimate : 0.0;
}

DeliveryPlan plan_delivery(CityMap& map, std::size_t depot,
                           const std::vector<std::size_t>& stops) {
    if (stops.empty()) {
        throw std::invalid_argument("plan_delivery: at least one stop is required");
    }

    routing::Graph& graph = map.graph();
    // Кэш включён: строки Dijkstra переиспользуются между шагами, а
    // update_edge_weight/remove_edge/add_edge его сбрасывают.
    graph.enable_caching(true);

    DeliveryPlan plan;
    plan.depot = depot;

    std::vector<std::size_t> remaining(stops);
    std::size_t current = depot;
    while (!remaining.empty()) {
        const std::vector<double> distances = graph.dijkstra(current);

        // Ближайшая из оставшихся остановок; при равенстве побеждает та,
        // что раньше в запросе, — результат воспроизводим.
        std::size_t next_index = remaining.size();
        double best_minutes = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < remaining.size(); ++i) {
            const double candidate = distances.at(remaining[i]);
            if (std::isfinite(candidate) && candidate < best_minutes) {
                best_minutes = candidate;
                next_index = i;
            }
        }
        if (next_index == remaining.size()) {
            throw std::runtime_error("stop " + std::to_string(remaining.front()) +
                                     " is unreachable from vertex " + std::to_string(current));
        }

        const std::size_t next = remaining[next_index];
        remaining.erase(remaining.begin() + static_cast<std::ptrdiff_t>(next_index));

        Leg leg;
        leg.from = current;
        leg.to = next;
        leg.minutes = best_minutes;
        leg.path = graph.a_star(current, next, [&map](std::size_t from, std::size_t to) {
            return map.heuristic_minutes(from, to);
        });
        if (leg.path.empty()) {
            throw std::runtime_error("a_star found no path from " + std::to_string(current) +
                                     " to " + std::to_string(next));
        }

        plan.total_minutes += leg.minutes;
        plan.order.push_back(next);
        plan.legs.push_back(std::move(leg));
        current = next;
    }

    return plan;
}

std::optional<double> path_minutes(const routing::Graph& graph,
                                   const std::vector<std::size_t>& path) {
    if (path.empty()) {
        return std::nullopt;
    }
    double total = 0.0;
    for (std::size_t i = 1; i < path.size(); ++i) {
        const std::optional<double> weight = graph.get_edge_weight(path[i - 1], path[i]);
        if (!weight.has_value()) {
            return std::nullopt;
        }
        total += *weight;
    }
    return total;
}

}  // namespace demo
