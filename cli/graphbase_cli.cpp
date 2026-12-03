#include "graphbase_cli.hpp"

#include <GraphBaseTool/graph.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <limits>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#ifndef GRAPHBASE_CLI_VERSION
#  define GRAPHBASE_CLI_VERSION "dev"
#endif

namespace routing::cli {

namespace {

using Json = nlohmann::ordered_json;

constexpr int kSchemaVersion = 1;

// Ошибка аргументов командной строки: код возврата 1, а не 2.
struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

const char* const kUsage = R"(graphbase — CLI над GraphBaseTool: граф из JSON/DOT, результат в JSON.

Использование:
  graphbase <команда> --graph <файл> [опции]

Команды:
  dijkstra         расстояния от --from; с --to — ещё и путь
  bellman-ford     расстояния и флаг достижимого отрицательного цикла
  floyd-warshall   матрица всех пар; с --from — одна строка матрицы
  info             размеры и статистика графа

Опции:
  --graph <файл>   входной граф: .json (массив рёбер или {"edges": [...]})
                   или .dot/.gv (подмножество Graphviz, только digraph)
  --from <N>       исходная вершина
  --to <N>         целевая вершина (только для dijkstra)
  -o, --out <файл> записать JSON в файл вместо stdout
  -h, --help       эта справка
  --version        версия

Недостижимые вершины в JSON — null, а не Infinity: JSON не знает бесконечностей.

Коды возврата: 0 — успех, 1 — ошибка аргументов, 2 — ошибка входных данных,
3 — ошибка ввода-вывода.

Пример:
  graphbase dijkstra --graph road.json --from 0 --to 7
)";

struct Options {
    std::string command;
    std::string graph_path;
    std::optional<std::size_t> source;
    std::optional<std::size_t> target;
    std::string output_path;
    bool help = false;
    bool version = false;
};

std::string lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

std::size_t parse_index(const std::string& text, const std::string& option) {
    if (text.empty()) {
        throw UsageError(option + ": ожидался номер вершины");
    }
    std::size_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            throw UsageError(option + ": ожидался номер вершины, получено '" + text + "'");
        }
        const std::size_t digit = static_cast<std::size_t>(c - '0');
        if (value > (std::numeric_limits<std::size_t>::max() - digit) / 10) {
            throw UsageError(option + ": номер вершины слишком велик");
        }
        value = value * 10 + digit;
    }
    return value;
}

Options parse_arguments(int argc, const char* const* argv) {
    Options options;
    std::vector<std::string> positional;

    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i] != nullptr ? argv[i] : std::string{};
        if (argument == "-h" || argument == "--help") {
            options.help = true;
            continue;
        }
        if (argument == "--version") {
            options.version = true;
            continue;
        }
        const auto take_value = [&](const std::string& name) {
            if (i + 1 >= argc || argv[i + 1] == nullptr) {
                throw UsageError("опция " + name + " требует значение");
            }
            return std::string{argv[++i]};
        };
        if (argument == "--graph") {
            options.graph_path = take_value(argument);
        } else if (argument == "--from") {
            options.source = parse_index(take_value(argument), argument);
        } else if (argument == "--to") {
            options.target = parse_index(take_value(argument), argument);
        } else if (argument == "-o" || argument == "--out") {
            options.output_path = take_value(argument);
        } else if (!argument.empty() && argument.front() == '-') {
            throw UsageError("неизвестная опция: " + argument);
        } else {
            positional.push_back(argument);
        }
    }

    if (positional.size() > 1) {
        throw UsageError("лишние аргументы: ожидалась одна команда, получено " +
                         std::to_string(positional.size()));
    }
    if (!positional.empty()) {
        options.command = positional.front();
    }
    return options;
}

Graph load_graph(const std::string& path) {
    if (path.empty()) {
        throw UsageError("не задан --graph <файл>");
    }
    // Расширение — только после последнего разделителя пути: каталог с точкой
    // (`~/.config/map`) не должен притворяться расширением.
    const std::size_t separator = path.find_last_of("/\\");
    const std::size_t dot = path.find_last_of('.');
    const bool has_extension =
        dot != std::string::npos && dot + 1 < path.size() &&
        (separator == std::string::npos || dot > separator);
    const std::string extension =
        has_extension ? lowercase(path.substr(dot + 1)) : std::string{};

    Graph graph;
    if (extension == "json") {
        graph.load_from_json(path);
    } else if (extension == "dot" || extension == "gv") {
        graph.load_from_dot(path);
    } else {
        throw UsageError("неизвестное расширение графа: " + path +
                         " (ожидается .json, .dot или .gv)");
    }
    return graph;
}

Json distances_to_json(const std::vector<double>& distances) {
    Json array = Json::array();
    for (const double distance : distances) {
        // Infinity не сериализуется в валидный JSON — отдаём null.
        array.push_back(std::isfinite(distance) ? Json(distance) : Json(nullptr));
    }
    return array;
}

Json matrix_to_json(const std::vector<std::vector<double>>& matrix) {
    Json rows = Json::array();
    for (const auto& row : matrix) {
        rows.push_back(distances_to_json(row));
    }
    return rows;
}

Json base_document(const std::string& algorithm, const Graph& graph) {
    Json document = Json::object();
    document["schema_version"] = kSchemaVersion;
    document["algorithm"] = algorithm;
    Json graph_info = Json::object();
    graph_info["vertices"] = graph.vertex_count();
    graph_info["edges"] = graph.edge_count();
    document["graph"] = std::move(graph_info);
    return document;
}

void require_vertex(const Graph& graph, std::size_t vertex, const std::string& algorithm) {
    if (vertex >= graph.vertex_count()) {
        throw std::out_of_range(algorithm + ": вершина " + std::to_string(vertex) +
                                " вне графа из " + std::to_string(graph.vertex_count()) +
                                " вершин");
    }
}

std::size_t require_source(const Options& options, const std::string& algorithm) {
    if (!options.source) {
        throw UsageError(algorithm + ": не задан --from <вершина>");
    }
    return *options.source;
}

Json run_dijkstra(const Graph& graph, const Options& options) {
    const std::size_t source = require_source(options, "dijkstra");
    require_vertex(graph, source, "dijkstra");

    Json document = base_document("dijkstra", graph);
    const std::vector<double> distances = graph.dijkstra(source);
    document["source"] = source;
    document["distances"] = distances_to_json(distances);

    if (!options.target) {
        return document;
    }

    const std::size_t target = *options.target;
    require_vertex(graph, target, "dijkstra");
    document["target"] = target;

    // Путь отдаёт библиотечный a_star с нулевой эвристикой: это тот же
    // Дейкстра, но с предшественниками. Своя копия обхода разошлась бы с
    // библиотекой при первой же правке алгоритма.
    const std::vector<std::size_t> path =
        graph.a_star(source, target, [](std::size_t, std::size_t) { return 0.0; });
    if (path.empty()) {
        document["path"] = nullptr;
        document["path_weight"] = nullptr;
    } else {
        document["path"] = path;
        document["path_weight"] = distances[target];
    }
    return document;
}

Json run_bellman_ford(const Graph& graph, const Options& options) {
    if (options.target) {
        throw UsageError(
            "bellman-ford: --to не поддерживается — библиотека не отдаёт путь при "
            "отрицательных весах; для неотрицательных используйте dijkstra");
    }
    const std::size_t source = require_source(options, "bellman-ford");
    require_vertex(graph, source, "bellman-ford");

    const auto [distances, has_negative_cycle] = graph.bellman_ford(source);

    Json document = base_document("bellman-ford", graph);
    document["source"] = source;
    document["has_negative_cycle"] = has_negative_cycle;
    document["distances"] = distances_to_json(distances);
    return document;
}

Json run_floyd_warshall(const Graph& graph, const Options& options) {
    if (options.target) {
        throw UsageError(
            "floyd-warshall: --to не поддерживается, используйте --from для одной строки");
    }

    Json document = base_document("floyd-warshall", graph);
    if (!options.source) {
        document["distances"] = matrix_to_json(graph.floyd_warshall());
        return document;
    }

    require_vertex(graph, *options.source, "floyd-warshall");
    const auto matrix = graph.floyd_warshall();
    document["source"] = *options.source;
    document["distances"] = distances_to_json(matrix[*options.source]);
    return document;
}

Json run_info(const Graph& graph, const Options& options) {
    if (options.source || options.target) {
        throw UsageError("info: --from/--to не применяются");
    }

    const GraphStats stats = graph.get_stats();
    Json document = base_document("info", graph);
    document["has_negative_cycle"] = graph.has_negative_cycle();
    Json stats_json = Json::object();
    stats_json["max_degree"] = stats.max_degree;
    stats_json["avg_degree"] = stats.avg_degree;
    stats_json["connected_components"] = stats.connected_components;
    stats_json["is_connected"] = stats.is_connected;
    document["stats"] = std::move(stats_json);
    return document;
}

Json execute(const Options& options) {
    // Команду проверяем до чтения файла: неизвестная команда — ошибка
    // аргументов (1), и она не должна зависеть от того, существует ли граф.
    const bool known = options.command == "dijkstra" || options.command == "bellman-ford" ||
                       options.command == "bellman_ford" ||
                       options.command == "floyd-warshall" ||
                       options.command == "floyd_warshall" || options.command == "info";
    if (!known) {
        throw UsageError("неизвестная команда: " + options.command);
    }

    const Graph graph = load_graph(options.graph_path);

    if (options.command == "dijkstra") {
        return run_dijkstra(graph, options);
    }
    if (options.command == "bellman-ford" || options.command == "bellman_ford") {
        return run_bellman_ford(graph, options);
    }
    if (options.command == "floyd-warshall" || options.command == "floyd_warshall") {
        return run_floyd_warshall(graph, options);
    }
    return run_info(graph, options);
}

void write_output(const Json& document, const std::string& path, std::ostream& out) {
    const std::string text = document.dump(2) + "\n";
    if (path.empty()) {
        out << text;
        if (!out) {
            throw std::runtime_error("не удалось записать результат в stdout");
        }
        return;
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        throw std::runtime_error("не удалось открыть файл для записи: " + path);
    }
    file << text;
    if (!file) {
        throw std::runtime_error("не удалось записать файл: " + path);
    }
}

}  // namespace

int run(int argc, const char* const* argv, std::ostream& out, std::ostream& err) {
    try {
        const Options options = parse_arguments(argc, argv);

        if (options.version) {
            out << "graphbase " << GRAPHBASE_CLI_VERSION << '\n';
            return kExitOk;
        }
        if (options.help) {
            out << kUsage;
            return kExitOk;
        }
        if (options.command.empty()) {
            err << "graphbase: не задана команда\n\n" << kUsage;
            return kExitUsage;
        }

        write_output(execute(options), options.output_path, out);
        return kExitOk;
    } catch (const UsageError& error) {
        err << "graphbase: " << error.what() << '\n';
        return kExitUsage;
    } catch (const std::out_of_range& error) {
        err << "graphbase: " << error.what() << '\n';
        return kExitInvalidInput;
    } catch (const std::invalid_argument& error) {
        err << "graphbase: " << error.what() << '\n';
        return kExitInvalidInput;
    } catch (const std::exception& error) {
        err << "graphbase: " << error.what() << '\n';
        return kExitIoError;
    }
}

}  // namespace routing::cli
