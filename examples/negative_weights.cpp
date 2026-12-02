// Пример: отрицательные веса на графе обменных курсов.
//
// Ребро A -> B с курсом rate получает вес -log(rate). Тогда сумма весов цикла
// равна -log(произведения курсов), и отрицательный цикл означает арбитраж:
// произведение курсов по кругу больше единицы.

#include <GraphBaseTool/graph.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

// Комиссия 0.5% на обратную сделку: без неё пары rate и 1/rate дают цикл
// ровно нулевого веса, который из-за округления выглядит отрицательным.
constexpr double kSpread = 0.995;

void add_rate(routing::Graph& graph, std::size_t from, std::size_t to, double rate) {
    graph.add_edge(from, to, -std::log(rate));
}

bool almost_equal(double lhs, double rhs) {
    return std::fabs(lhs - rhs) <= 1e-9 * std::max({1.0, std::fabs(lhs), std::fabs(rhs)});
}

// Сумма весов рёбер цикла; nullopt, если цикл пуст или в графе нет какого-то
// из его рёбер.
std::optional<double> cycle_weight(const routing::Graph& graph,
                                   const std::vector<std::size_t>& cycle) {
    if (cycle.empty()) {
        return std::nullopt;
    }

    double total = 0.0;
    for (std::size_t i = 0; i < cycle.size(); ++i) {
        const auto weight = graph.get_edge_weight(cycle[i], cycle[(i + 1) % cycle.size()]);
        if (!weight) {
            return std::nullopt;
        }
        total += *weight;
    }
    return total;
}

// Печатает цикл в порядке обхода и его доходность в процентах.
void print_cycle(const routing::Graph& graph, const std::vector<std::string>& names,
                 const std::vector<std::size_t>& cycle) {
    if (cycle.empty()) {
        std::cout << "  цикл не найден\n";
        return;
    }

    for (const std::size_t vertex : cycle) {
        std::cout << "  " << names[vertex] << " -> ";
    }
    std::cout << names[cycle.front()] << '\n';

    const auto weight = cycle_weight(graph, cycle);
    if (!weight) {
        std::cout << "  цикл не замкнут в графе\n";
        return;
    }

    std::cout << "  вес цикла: " << std::setprecision(6) << *weight
              << ", доходность: " << std::fixed << std::setprecision(2)
              << (std::exp(-*weight) - 1.0) * 100.0 << " %\n";
}

}  // namespace

int main() {
    const std::vector<std::string> names = {"USD", "EUR", "GBP"};

    // --- Граф с арбитражем: USD -> EUR -> GBP -> USD выгоднее, чем держать USD.
    routing::Graph arbitrage;
    for (std::size_t i = 0; i < names.size(); ++i) {
        arbitrage.add_vertex();
    }
    add_rate(arbitrage, 0, 1, 0.92);            // USD -> EUR
    add_rate(arbitrage, 1, 2, 0.86);            // EUR -> GBP
    add_rate(arbitrage, 2, 0, 1.27);            // GBP -> USD
    add_rate(arbitrage, 1, 0, kSpread / 0.92);  // EUR -> USD
    add_rate(arbitrage, 2, 1, kSpread / 0.86);  // GBP -> EUR
    add_rate(arbitrage, 0, 2, kSpread / 1.27);  // USD -> GBP

    const auto [distances, has_cycle] = arbitrage.bellman_ford(0);
    (void)distances;  // при отрицательном цикле это не кратчайшие расстояния

    std::cout << "Рынок с арбитражем:\n";
    std::cout << "  bellman_ford(USD): отрицательный цикл = "
              << (has_cycle ? "да" : "нет") << '\n';
    std::cout << "  has_negative_cycle() = "
              << (arbitrage.has_negative_cycle() ? "да" : "нет") << '\n';
    std::cout << "  найденный цикл (вес в логарифмах):\n";
    const auto cycle = arbitrage.get_negative_cycle();
    print_cycle(arbitrage, names, cycle);
    const auto found_weight = cycle_weight(arbitrage, cycle);

    // --- Тот же рынок без арбитража: кросс-курс согласован с двумя сделками.
    routing::Graph fair;
    for (std::size_t i = 0; i < names.size(); ++i) {
        fair.add_vertex();
    }
    constexpr double kUsdToGbp = 0.92 * 0.86;  // кросс-курс без арбитража
    add_rate(fair, 0, 1, 0.92);
    add_rate(fair, 1, 0, kSpread / 0.92);
    add_rate(fair, 1, 2, 0.86);
    add_rate(fair, 2, 1, kSpread / 0.86);
    add_rate(fair, 0, 2, kUsdToGbp);
    add_rate(fair, 2, 0, kSpread / kUsdToGbp);

    const auto [fair_distances, fair_cycle] = fair.bellman_ford(0);
    std::cout << "\nСогласованный рынок:\n";
    std::cout << "  bellman_ford(USD): отрицательный цикл = "
              << (fair_cycle ? "да" : "нет") << '\n';
    std::cout << "  has_negative_cycle() = "
              << (fair.has_negative_cycle() ? "да" : "нет") << '\n';

    // Расстояние в логарифмах переводим обратно в курс: rate = exp(-distance).
    for (std::size_t i = 1; i < names.size(); ++i) {
        const double rate = std::exp(-fair_distances[i]);
        std::cout << "  USD -> " << names[i] << ": " << std::fixed
                  << std::setprecision(4) << rate << '\n';
    }

    // Цикл из get_negative_cycle() должен быть замкнут рёбрами графа и иметь
    // отрицательный суммарный вес.
    const bool cycle_ok = found_weight.has_value() && *found_weight < 0.0;

    const bool ok = has_cycle && cycle_ok && !fair_cycle && !fair.has_negative_cycle() &&
                    almost_equal(std::exp(-fair_distances[2]), kUsdToGbp);
    std::cout << (ok ? "OK: negative_weights\n" : "FAIL: negative_weights\n");
    return ok ? 0 : 1;
}
