// Пример интеграции: приложение-потребитель библиотеки GraphBaseTool.
//
// Собирается отдельным проектом через find_package(GraphBaseTool CONFIG REQUIRED)
// и делает то же, что реальный диспетчер доставки:
//   1) читает улицы из DOT и координаты из CSV;
//   2) строит порядок объезда остановок по расстояниям Dijkstra;
//   3) каждое плечо проводит A* с допустимой эвристикой и сверяет с Dijkstra;
//   4) «закрывает» ребро на ремонт (вес вдвое больше) и пересчитывает маршрут:
//      кэш обязан сброситься, иначе останутся старые расстояния.
//
// Код возврата: 0 — всё сошлось, 1 — самопроверка не прошла, 2 — ошибка
// входных данных. Поэтому приложение годится и как smoke-тест в ctest.

#include "dispatch.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct Options {
    std::string dot_path;
    std::string coords_path;
    std::size_t depot = 0;
    std::vector<std::size_t> stops;
    bool json = false;
};

// Изменение веса одного ребра — демонстрация инвалидации кэша.
struct TrafficChange {
    std::size_t from = 0;
    std::size_t to = 0;
    double old_minutes = 0.0;
    double new_minutes = 0.0;
    std::size_t changed_distances = 0;
};

std::size_t parse_index(const std::string& text, const std::string& what) {
    if (text.empty() || text.front() == '-') {
        throw std::invalid_argument(what + " must be a non-negative integer, got '" + text + "'");
    }
    std::size_t pos = 0;
    unsigned long long value = 0;
    try {
        value = std::stoull(text, &pos);
    } catch (const std::exception&) {
        throw std::invalid_argument(what + " must be a non-negative integer, got '" + text + "'");
    }
    if (pos != text.size()) {
        throw std::invalid_argument(what + " has trailing characters: '" + text + "'");
    }
    if constexpr (sizeof(unsigned long long) > sizeof(std::size_t)) {
        if (value > static_cast<unsigned long long>(std::numeric_limits<std::size_t>::max())) {
            throw std::invalid_argument(what + " is too large: '" + text + "'");
        }
    }
    return static_cast<std::size_t>(value);
}

Options parse_options(int argc, char** argv) {
    Options options;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--json") {
            options.json = true;
            continue;
        }
        if (!argument.empty() && argument.front() == '-') {
            throw std::invalid_argument("unknown option: " + argument);
        }
        positional.push_back(argument);
    }
    if (positional.size() < 4) {
        throw std::invalid_argument(
            "usage: delivery_router [--json] <graph.dot> <coords.csv> <depot> <stop> [<stop> ...]");
    }

    options.dot_path = positional[0];
    options.coords_path = positional[1];
    options.depot = parse_index(positional[2], "depot");
    for (std::size_t i = 3; i < positional.size(); ++i) {
        options.stops.push_back(parse_index(positional[i], "stop"));
    }

    std::vector<std::size_t> unique_stops = options.stops;
    std::sort(unique_stops.begin(), unique_stops.end());
    if (std::adjacent_find(unique_stops.begin(), unique_stops.end()) != unique_stops.end()) {
        throw std::invalid_argument("each stop must be requested only once");
    }
    // Склад — начало маршрута, а не остановка: иначе первое «плечо» выродится
    // в путь из вершины в неё же и проверка трафика не запустится.
    if (std::binary_search(unique_stops.begin(), unique_stops.end(), options.depot)) {
        throw std::invalid_argument("depot must not be listed among stops");
    }
    return options;
}

bool close_enough(double lhs, double rhs) {
    // Недостижимые пары дают infinity с обеих сторон: это равенство, а не
    // расхождение, поэтому NaN из inf - inf сюда не пускаем.
    if (std::isinf(lhs) || std::isinf(rhs)) {
        return lhs == rhs;
    }
    const double scale = std::max({1.0, std::fabs(lhs), std::fabs(rhs)});
    return std::fabs(lhs - rhs) <= 1e-9 * scale;
}

// Самопроверка плана: маршрут связный, покрывает ровно запрошенные остановки,
// а стоимость каждого плеча по весам рёбер совпадает с Dijkstra и с A*.
// Проверки копятся в problems, чтобы отчёт показал все расхождения сразу.
void verify_plan(const demo::CityMap& map, const demo::DeliveryPlan& plan,
                 const std::vector<std::size_t>& stops, std::vector<std::string>& problems) {
    const routing::Graph& graph = map.graph();

    std::vector<std::size_t> expected_order = stops;
    std::sort(expected_order.begin(), expected_order.end());
    std::vector<std::size_t> actual_order = plan.order;
    std::sort(actual_order.begin(), actual_order.end());
    if (actual_order != expected_order) {
        problems.emplace_back("plan visits a wrong set of stops");
    }

    double total = 0.0;
    std::size_t expected_from = plan.depot;
    for (const auto& leg : plan.legs) {
        const std::string where =
            std::to_string(leg.from) + " -> " + std::to_string(leg.to);
        if (leg.from != expected_from) {
            problems.emplace_back("route is not connected at " + where);
        }
        expected_from = leg.to;

        if (leg.path.empty() || leg.path.front() != leg.from || leg.path.back() != leg.to) {
            problems.emplace_back("A* path does not connect " + where);
            continue;
        }

        const std::optional<double> cost = demo::path_minutes(graph, leg.path);
        if (!cost.has_value()) {
            problems.emplace_back("A* path " + where + " uses a missing edge");
            continue;
        }
        if (!close_enough(*cost, leg.minutes)) {
            problems.emplace_back("A* cost " + std::to_string(*cost) +
                                  " differs from Dijkstra " + std::to_string(leg.minutes) +
                                  " for " + where);
        }
        const std::vector<double> distances = graph.dijkstra(leg.from);
        if (!close_enough(distances.at(leg.to), leg.minutes)) {
            problems.emplace_back("leg " + where + " does not match the shortest distance");
        }
        total += leg.minutes;
    }

    if (!close_enough(total, plan.total_minutes)) {
        problems.emplace_back("plan total does not equal the sum of legs");
    }
}

std::string format_route(const demo::CityMap& map, const demo::DeliveryPlan& plan) {
    std::ostringstream out;
    out << plan.depot;
    for (const std::size_t stop : plan.order) {
        out << " → " << stop;
    }
    out << " («" << map.intersection(plan.depot).name << "»";
    for (const std::size_t stop : plan.order) {
        out << " → «" << map.intersection(stop).name << "»";
    }
    out << ')';
    return out.str();
}

std::string json_escape(const std::string& text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (const char ch : text) {
        if (ch == '"' || ch == '\\') {
            escaped.push_back('\\');
        }
        escaped.push_back(ch);
    }
    return escaped;
}

std::string to_json(const demo::CityMap& map, const Options& options,
                    const demo::DeliveryPlan& plan,
                    const std::optional<TrafficChange>& traffic,
                    const std::optional<demo::DeliveryPlan>& updated_plan, bool cache_checked,
                    const std::vector<std::string>& problems) {
    std::ostringstream out;
    out << std::setprecision(10);
    out << "{\n";
    out << "  \"schema_version\": 1,\n";
    out << "  \"graph\": {\"vertices\": " << map.size()
        << ", \"edges\": " << map.graph().edge_count()
        << ", \"max_speed_km_per_min\": " << map.max_speed_km_per_min() << "},\n";
    out << "  \"request\": {\"depot\": " << options.depot << ", \"stops\": [";
    for (std::size_t i = 0; i < options.stops.size(); ++i) {
        out << (i == 0 ? "" : ", ") << options.stops[i];
    }
    out << "]},\n";

    out << "  \"plan\": {\n    \"order\": [";
    for (std::size_t i = 0; i < plan.order.size(); ++i) {
        out << (i == 0 ? "" : ", ") << plan.order[i];
    }
    out << "],\n    \"legs\": [\n";
    for (std::size_t i = 0; i < plan.legs.size(); ++i) {
        const auto& leg = plan.legs[i];
        out << "      {\"from\": " << leg.from << ", \"to\": " << leg.to
            << ", \"minutes\": " << leg.minutes << ", \"path\": [";
        for (std::size_t j = 0; j < leg.path.size(); ++j) {
            out << (j == 0 ? "" : ", ") << leg.path[j];
        }
        out << "]}" << (i + 1 == plan.legs.size() ? "" : ",") << "\n";
    }
    out << "    ],\n    \"total_minutes\": " << plan.total_minutes << "\n  },\n";

    out << "  \"traffic\": ";
    if (!traffic.has_value()) {
        out << "null";
    } else {
        out << "{\"from\": " << traffic->from << ", \"to\": " << traffic->to
            << ", \"old_minutes\": " << traffic->old_minutes
            << ", \"new_minutes\": " << traffic->new_minutes
            << ", \"changed_distances\": " << traffic->changed_distances;
        if (updated_plan.has_value()) {
            out << ", \"replanned_total_minutes\": " << updated_plan->total_minutes;
        }
        out << "}";
    }
    out << ",\n";

    out << "  \"checks\": {\"passed\": " << (problems.empty() ? "true" : "false")
        << ", \"cache_checked\": " << (cache_checked ? "true" : "false")
        << ", \"problems\": [";
    for (std::size_t i = 0; i < problems.size(); ++i) {
        out << (i == 0 ? "" : ", ") << '"' << json_escape(problems[i]) << '"';
    }
    out << "]}\n";
    out << "}\n";
    return out.str();
}

void print_human(const demo::CityMap& map, const Options& options,
                 const demo::DeliveryPlan& plan,
                 const std::optional<TrafficChange>& traffic,
                 const std::optional<demo::DeliveryPlan>& updated_plan, bool cache_checked,
                 const std::vector<std::string>& problems) {
    std::cout << "Улицы: перекрёстков — " << map.size() << ", рёбер — "
              << map.graph().edge_count() << "; максимальная скорость из данных — "
              << std::fixed << std::setprecision(3) << map.max_speed_km_per_min()
              << " км/мин\n";

    std::cout << "Заказ: склад «" << map.intersection(options.depot).name << "» ("
              << options.depot << "), остановки:";
    for (const std::size_t stop : options.stops) {
        std::cout << " «" << map.intersection(stop).name << "» (" << stop << ")";
    }
    std::cout << "\n\n";

    std::cout << "Маршрут " << format_route(map, plan) << ", всего " << std::setprecision(2)
              << plan.total_minutes << " мин\n";
    for (const auto& leg : plan.legs) {
        std::cout << "  " << leg.from << " → " << leg.to << "  «"
                  << map.intersection(leg.from).name << "» → «"
                  << map.intersection(leg.to).name << "»: " << leg.minutes
                  << " мин, вершин в пути: " << leg.path.size() << '\n';
    }

    if (traffic.has_value()) {
        std::cout << "\nТрафик: ребро " << traffic->from << " → " << traffic->to
                  << " подорожало " << traffic->old_minutes << " → " << traffic->new_minutes
                  << " мин; изменилось расстояний от склада: " << traffic->changed_distances
                  << "\n";
        if (updated_plan.has_value()) {
            std::cout << "Пересчёт " << format_route(map, *updated_plan) << ", всего "
                      << updated_plan->total_minutes << " мин\n";
        }
    } else {
        std::cout << "\nТрафик: проверка пропущена — на первом плече нет рёбер "
                     "с положительным весом\n";
    }

    if (problems.empty()) {
        std::cout << "\nПроверки: A* совпал с Dijkstra на каждом плече";
        if (cache_checked) {
            std::cout << ", результат после изменения веса совпал с пересчётом с нуля";
        }
        std::cout << " — OK\n";
    } else {
        std::cerr << "\nПроверки не прошли (" << problems.size() << "):\n";
        for (const auto& problem : problems) {
            std::cerr << "  - " << problem << '\n';
        }
    }
}

int run(int argc, char** argv) {
    const Options options = parse_options(argc, argv);
    demo::CityMap map = demo::CityMap::load(options.dot_path, options.coords_path);
    routing::Graph& graph = map.graph();

    // Индексы проверяем до обращения к вершинам, чтобы ошибка запроса была
    // внятной, а не std::out_of_range из недр алгоритма.
    const auto check_vertex = [&map](std::size_t id, const char* what) {
        if (id >= map.size()) {
            throw std::invalid_argument(std::string(what) + " " + std::to_string(id) +
                                        " is out of range for a graph of " +
                                        std::to_string(map.size()) + " vertices");
        }
    };
    check_vertex(options.depot, "depot");
    for (const std::size_t stop : options.stops) {
        check_vertex(stop, "stop");
    }

    // Строка Dijkstra от склада прогревает кэш и одновременно проверяет
    // достижимость остановок: недостижимая остановка — ошибка запроса, а не
    // повод планировать заведомо неполный маршрут.
    const std::vector<double> depot_distances = graph.dijkstra(options.depot);
    for (const std::size_t stop : options.stops) {
        if (!std::isfinite(depot_distances.at(stop))) {
            throw std::runtime_error("stop " + std::to_string(stop) +
                                     " is unreachable from depot " + std::to_string(options.depot));
        }
    }

    const demo::DeliveryPlan plan = demo::plan_delivery(map, options.depot, options.stops);

    std::vector<std::string> problems;
    verify_plan(map, plan, options.stops, problems);

    // Трафик: самое тяжёлое ребро первого плеча дорожает вдвое. Проверяем,
    // что update_edge_weight сбросил кэш и расстояния пересчитались.
    std::optional<TrafficChange> traffic;
    std::optional<demo::DeliveryPlan> updated_plan;
    bool cache_checked = false;
    const auto& first_path = plan.legs.front().path;
    if (first_path.size() >= 2) {
        std::size_t edge_from = first_path[0];
        std::size_t edge_to = first_path[1];
        double heaviest = graph.get_edge_weight(edge_from, edge_to).value_or(0.0);
        for (std::size_t i = 2; i < first_path.size(); ++i) {
            const std::optional<double> weight =
                graph.get_edge_weight(first_path[i - 1], first_path[i]);
            if (weight.has_value() && *weight > heaviest) {
                heaviest = *weight;
                edge_from = first_path[i - 1];
                edge_to = first_path[i];
            }
        }

        if (heaviest > 0.0) {
            traffic = TrafficChange{edge_from, edge_to, heaviest, heaviest * 2.0, 0};

            const std::vector<double> before = graph.dijkstra(options.depot);
            graph.update_edge_weight(edge_from, edge_to, heaviest * 2.0);
            const std::vector<double> after = graph.dijkstra(options.depot);

            const std::optional<double> updated_weight = graph.get_edge_weight(edge_from, edge_to);
            if (!updated_weight.has_value() || !close_enough(*updated_weight, heaviest * 2.0)) {
                problems.emplace_back("update_edge_weight did not change the edge weight");
            }

            std::size_t changed = 0;
            for (std::size_t vertex = 0; vertex < before.size(); ++vertex) {
                if (after[vertex] < before[vertex] && !close_enough(after[vertex], before[vertex])) {
                    problems.emplace_back("distance to vertex " + std::to_string(vertex) +
                                          " decreased after the edge became slower");
                }
                if (!close_enough(after[vertex], before[vertex])) {
                    ++changed;
                }
            }
            traffic->changed_distances = changed;

            // Кэш мог просто не устареть: если подорожавшее ребро не лежало ни
            // на одном кратчайшем пути, расстояния и не должны измениться.
            // Поэтому устаревание проверяется напрямую — пересчётом с нуля:
            // результат из кэша обязан с ним совпасть.
            graph.clear_cache();
            const std::vector<double> recomputed = graph.dijkstra(options.depot);
            for (std::size_t vertex = 0; vertex < after.size(); ++vertex) {
                if (!close_enough(after[vertex], recomputed[vertex])) {
                    problems.emplace_back("cached distance to vertex " +
                                          std::to_string(vertex) +
                                          " differs from a full recomputation after update");
                }
            }
            cache_checked = true;

            updated_plan = demo::plan_delivery(map, options.depot, options.stops);
            verify_plan(map, *updated_plan, options.stops, problems);
        }
    }

    if (options.json) {
        std::cout << to_json(map, options, plan, traffic, updated_plan, cache_checked, problems);
    } else {
        print_human(map, options, plan, traffic, updated_plan, cache_checked, problems);
    }
    return problems.empty() ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "delivery_router: " << error.what() << '\n';
        return 2;
    }
}
