#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include <GraphBaseTool/graph.hpp>

namespace demo {

// Перекрёсток с координатами. Библиотека хранит только топологию и веса,
// поэтому подписи и геометрия лежат рядом — в CSV рядом с DOT.
struct Intersection {
    std::size_t id = 0;
    std::string name;
    double x_km = 0.0;
    double y_km = 0.0;
};

// Уличная сеть: граф плюс координаты. Данные читаются из двух файлов, чтобы
// менять карту без пересборки приложения.
class CityMap {
public:
    [[nodiscard]] static CityMap load(const std::string& dot_path,
                                      const std::string& coords_path);

    [[nodiscard]] routing::Graph& graph() noexcept { return graph_; }
    [[nodiscard]] const routing::Graph& graph() const noexcept { return graph_; }

    // Бросает std::out_of_range, если перекрёстка с таким id нет.
    [[nodiscard]] const Intersection& intersection(std::size_t id) const;

    [[nodiscard]] std::size_t size() const noexcept { return intersections_.size(); }

    // Максимальная скорость, которую можно вывести из данных:
    // max по рёбрам dist_km / weight_min. Нужна для эвристики A*.
    [[nodiscard]] double max_speed_km_per_min() const noexcept { return max_speed_; }

    [[nodiscard]] double straight_line_km(std::size_t from, std::size_t to) const;

    // Допустимая эвристика для A*: время по прямой на максимальной скорости из
    // данных. Реальный маршрут не короче прямого расстояния, поэтому оценка
    // никогда не завышает стоимость.
    [[nodiscard]] double heuristic_minutes(std::size_t from, std::size_t to) const;

private:
    routing::Graph graph_;
    std::vector<Intersection> intersections_;  // индекс = id перекрёстка
    double max_speed_ = 0.0;
};

// Одно плечо маршрута: от склада/остановки до следующей остановки.
struct Leg {
    std::size_t from = 0;
    std::size_t to = 0;
    // Время в минутах: расстояние Dijkstra, с которым сверяется A*.
    double minutes = 0.0;
    // Вершины пути в порядке следования, включая обе конечные.
    std::vector<std::size_t> path;
};

struct DeliveryPlan {
    std::size_t depot = 0;
    std::vector<std::size_t> order;  // остановки в порядке объезда
    std::vector<Leg> legs;
    double total_minutes = 0.0;
};

// Порядок объезда — жадный «ближайший сосед» по расстояниям Dijkstra
// (кэш включён), сами плечи строятся A* с эвристикой из CityMap.
// Бросает std::runtime_error, если остановка недостижима.
[[nodiscard]] DeliveryPlan plan_delivery(CityMap& map, std::size_t depot,
                                         const std::vector<std::size_t>& stops);

// Стоимость пути по весам рёбер. nullopt, если какого-то ребра пути нет;
// путь из одной вершины стоит 0.
[[nodiscard]] std::optional<double> path_minutes(const routing::Graph& graph,
                                                 const std::vector<std::size_t>& path);

}  // namespace demo
