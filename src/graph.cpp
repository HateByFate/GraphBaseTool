#if defined(_WIN32)
#  define NOMINMAX
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <psapi.h>
#elif defined(__linux__) || defined(__unix__)
#  include <unistd.h>
#endif

#include <GraphBaseTool/graph.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

namespace routing {

namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();

// Разумный предел на индекс вершины из файла: защищает от переполнения
// max_index + 1 и от случайной аллокации под 10^9 вершин.
constexpr std::size_t kMaxLoadedVertexIndex = 10'000'000;

void require_finite_weight(double weight) {
    if (!std::isfinite(weight)) {
        throw std::invalid_argument("edge weight must be finite");
    }
}

std::string trim_left(const std::string& line) {
    const auto first = std::find_if_not(line.begin(), line.end(), [](unsigned char c) {
        return std::isspace(c) != 0;
    });
    return std::string(first, line.end());
}

}  // namespace

// ---------------------------------------------------------------------------
// DynamicBitset
// ---------------------------------------------------------------------------

DynamicBitset::DynamicBitset(std::size_t bits) : size_(bits) {
    // (bits + 63) / 64 переполнялось у SIZE_MAX: words_ оставался пустым, а
    // size_ — огромным, и set() писал за границу. Такие размеры отвергаем.
    if (bits > std::numeric_limits<std::size_t>::max() - 63) {
        throw std::length_error("DynamicBitset: requested size is too large");
    }
    words_.assign(bits / 64 + (bits % 64 != 0 ? 1 : 0), 0);
}

void DynamicBitset::set(std::size_t pos) {
    if (pos >= size_) {
        throw std::out_of_range("DynamicBitset::set: index out of range");
    }
    words_[pos / 64] |= (std::uint64_t{1} << (pos % 64));
}

bool DynamicBitset::test(std::size_t pos) const {
    if (pos >= size_) {
        throw std::out_of_range("DynamicBitset::test: index out of range");
    }
    return ((words_[pos / 64] >> (pos % 64)) & std::uint64_t{1}) != 0;
}

void DynamicBitset::operator|=(const DynamicBitset& other) {
    if (other.size_ != size_) {
        throw std::invalid_argument("DynamicBitset::operator|=: size mismatch");
    }
    for (std::size_t i = 0; i < words_.size(); ++i) {
        words_[i] |= other.words_[i];
    }
}

// ---------------------------------------------------------------------------
// Служебные проверки
// ---------------------------------------------------------------------------

void Graph::validate_vertex(std::size_t vertex) const {
    if (vertex >= vertex_count_) {
        throw std::out_of_range("vertex index out of range");
    }
}

void Graph::validate_no_negative_weights() const {
    for (const auto& edges : adjacency_) {
        for (const auto& edge : edges) {
            if (edge.weight < 0.0) {
                throw std::invalid_argument(
                    "negative edge weight is not supported by this algorithm");
            }
        }
    }
}

void Graph::invalidate_cache() const {
    distance_cache_.clear();
}

// ---------------------------------------------------------------------------
// Построение графа
// ---------------------------------------------------------------------------

std::size_t Graph::add_vertex() {
    adjacency_.emplace_back();
    // Отложенный reserve(): вершины добавляются уже после предвыделения,
    // поэтому целевой размер списка рёбер применяем здесь.
    if (reserve_edges_per_vertex_ != 0) {
        adjacency_.back().reserve(reserve_edges_per_vertex_);
    }
    invalidate_cache();
    return vertex_count_++;
}

void Graph::add_edge(const Edge& edge) {
    add_edge(edge.from, edge.to, edge.weight);
}

void Graph::add_edge(std::size_t from, std::size_t to, double weight) {
    validate_vertex(from);
    validate_vertex(to);
    require_finite_weight(weight);

    auto& edges = adjacency_[from];
    const auto it = std::find_if(edges.begin(), edges.end(),
                                 [to](const InternalEdge& e) { return e.to == to; });
    if (it != edges.end()) {
        // Повторное ребро обновляет вес, а не плодит дубликаты.
        it->weight = weight;
    } else {
        edges.push_back({to, weight});
        ++edge_count_;
    }
    invalidate_cache();
}

bool Graph::remove_edge(std::size_t from, std::size_t to) {
    validate_vertex(from);
    validate_vertex(to);

    auto& edges = adjacency_[from];
    const auto it = std::find_if(edges.begin(), edges.end(),
                                 [to](const InternalEdge& e) { return e.to == to; });
    if (it == edges.end()) {
        return false;
    }
    edges.erase(it);
    --edge_count_;
    invalidate_cache();
    return true;
}

void Graph::update_edge_weight(std::size_t from, std::size_t to, double weight) {
    validate_vertex(from);
    validate_vertex(to);
    require_finite_weight(weight);

    auto& edges = adjacency_[from];
    const auto it = std::find_if(edges.begin(), edges.end(),
                                 [to](const InternalEdge& e) { return e.to == to; });
    if (it == edges.end()) {
        throw std::invalid_argument("update_edge_weight: edge does not exist");
    }
    it->weight = weight;
    invalidate_cache();
}

// ---------------------------------------------------------------------------
// Запросы
// ---------------------------------------------------------------------------

bool Graph::has_edge(std::size_t from, std::size_t to) const {
    validate_vertex(from);
    validate_vertex(to);
    const auto& edges = adjacency_[from];
    return std::any_of(edges.begin(), edges.end(),
                       [to](const InternalEdge& e) { return e.to == to; });
}

std::optional<double> Graph::get_edge_weight(std::size_t from, std::size_t to) const {
    validate_vertex(from);
    validate_vertex(to);
    for (const auto& edge : adjacency_[from]) {
        if (edge.to == to) {
            return edge.weight;
        }
    }
    return std::nullopt;
}

std::vector<Edge> Graph::get_neighbors(std::size_t vertex) const {
    validate_vertex(vertex);
    std::vector<Edge> neighbors;
    neighbors.reserve(adjacency_[vertex].size());
    for (const auto& edge : adjacency_[vertex]) {
        neighbors.push_back({vertex, edge.to, edge.weight});
    }
    return neighbors;
}

// ---------------------------------------------------------------------------
// Кратчайшие пути
// ---------------------------------------------------------------------------

std::vector<double> Graph::dijkstra(std::size_t start) const {
    validate_vertex(start);

    if (caching_enabled_) {
        const auto cached = distance_cache_.find(start);
        if (cached != distance_cache_.end()) {
            return cached->second;
        }
    }

    validate_no_negative_weights();

    const std::size_t n = vertex_count_;
    std::vector<double> distances(n, kInfinity);
    distances[start] = 0.0;

    using Node = std::pair<double, std::size_t>;
    std::priority_queue<Node, std::vector<Node>, std::greater<>> queue;
    queue.push({0.0, start});

    while (!queue.empty()) {
        const auto [dist, u] = queue.top();
        queue.pop();
        if (dist > distances[u]) {
            continue;
        }
        for (const auto& edge : adjacency_[u]) {
            const double candidate = dist + edge.weight;
            if (candidate < distances[edge.to]) {
                distances[edge.to] = candidate;
                queue.push({candidate, edge.to});
            }
        }
    }

    if (caching_enabled_) {
        distance_cache_[start] = distances;
    }
    return distances;
}

std::pair<std::vector<double>, bool> Graph::bellman_ford(std::size_t start) const {
    validate_vertex(start);

    const std::size_t n = vertex_count_;
    // Копим в long double: сумма нескольких больших по модулю отрицательных
    // весов не должна переполняться в -inf, иначе релаксация перестаёт
    // детектироваться и флаг отрицательного цикла врёт. На MSVC long double
    // совпадает с double — там диапазон тот же, но поведение остаётся корректным.
    const long double kInfLd = std::numeric_limits<long double>::infinity();
    std::vector<long double> work(n, kInfLd);
    work[start] = 0.0L;

    for (std::size_t iter = 0; iter + 1 < n; ++iter) {
        bool changed = false;
        for (std::size_t u = 0; u < n; ++u) {
            if (work[u] == kInfLd) {
                continue;
            }
            for (const auto& edge : adjacency_[u]) {
                const long double candidate = work[u] + static_cast<long double>(edge.weight);
                if (candidate < work[edge.to]) {
                    work[edge.to] = candidate;
                    changed = true;
                }
            }
        }
        if (!changed) {
            break;
        }
    }

    bool has_cycle = false;
    for (std::size_t u = 0; u < n; ++u) {
        if (work[u] == kInfLd) {
            continue;
        }
        for (const auto& edge : adjacency_[u]) {
            if (work[u] + static_cast<long double>(edge.weight) < work[edge.to]) {
                has_cycle = true;
                break;
            }
        }
        if (has_cycle) {
            break;
        }
    }

    std::vector<double> distances(n);
    for (std::size_t i = 0; i < n; ++i) {
        distances[i] = static_cast<double>(work[i]);
    }
    return {std::move(distances), has_cycle};
}

bool Graph::has_negative_cycle() const {
    const std::size_t n = vertex_count_;
    if (n == 0) {
        return false;
    }

    // Виртуальный источник: все расстояния стартуют с нуля, поэтому
    // отрицательный цикл находится в любой компоненте графа.
    // long double — чтобы сумма больших отрицательных весов не дала -inf.
    std::vector<long double> distances(n, 0.0L);
    for (std::size_t iter = 0; iter + 1 < n; ++iter) {
        bool changed = false;
        for (std::size_t u = 0; u < n; ++u) {
            for (const auto& edge : adjacency_[u]) {
                const long double candidate = distances[u] + static_cast<long double>(edge.weight);
                if (candidate < distances[edge.to]) {
                    distances[edge.to] = candidate;
                    changed = true;
                }
            }
        }
        if (!changed) {
            return false;
        }
    }

    for (std::size_t u = 0; u < n; ++u) {
        for (const auto& edge : adjacency_[u]) {
            if (distances[u] + static_cast<long double>(edge.weight) < distances[edge.to]) {
                return true;
            }
        }
    }
    return false;
}

std::vector<std::size_t> Graph::get_negative_cycle() const {
    const std::size_t n = vertex_count_;
    if (n == 0) {
        return {};
    }

    std::vector<long double> distances(n, 0.0L);
    std::vector<std::size_t> predecessor(n, n);
    std::size_t cycle_start = n;

    for (std::size_t iter = 0; iter < n; ++iter) {
        bool changed = false;
        for (std::size_t u = 0; u < n; ++u) {
            for (const auto& edge : adjacency_[u]) {
                const long double candidate = distances[u] + static_cast<long double>(edge.weight);
                if (candidate < distances[edge.to]) {
                    distances[edge.to] = candidate;
                    predecessor[edge.to] = u;
                    changed = true;
                    if (iter == n - 1) {
                        cycle_start = edge.to;
                    }
                }
            }
        }
        if (!changed) {
            return {};
        }
    }

    if (cycle_start == n) {
        return {};
    }

    // Отступаем на n шагов, чтобы гарантированно попасть внутрь цикла.
    std::size_t v = cycle_start;
    for (std::size_t i = 0; i < n; ++i) {
        if (predecessor[v] == n) {
            return {};
        }
        v = predecessor[v];
    }

    std::vector<std::size_t> cycle;
    std::size_t current = v;
    do {
        cycle.push_back(current);
        current = predecessor[current];
    } while (current != v);

    std::reverse(cycle.begin(), cycle.end());
    return cycle;
}

// ---------------------------------------------------------------------------
// Floyd-Warshall
// ---------------------------------------------------------------------------

std::vector<std::vector<double>> Graph::floyd_warshall_init() const {
    const std::size_t n = vertex_count_;
    std::vector<std::vector<double>> dist(n, std::vector<double>(n, kInfinity));
    for (std::size_t i = 0; i < n; ++i) {
        dist[i][i] = 0.0;
    }
    for (std::size_t u = 0; u < n; ++u) {
        for (const auto& edge : adjacency_[u]) {
            dist[u][edge.to] = std::min(dist[u][edge.to], edge.weight);
        }
    }
    return dist;
}

std::vector<std::vector<double>> Graph::floyd_warshall() const {
    auto dist = floyd_warshall_init();
    const std::size_t n = vertex_count_;

    // Снимок строки и столбца k: при отрицательном цикле (dist[k][k] < 0)
    // чтение dist[i][k] уже после обновления в этом же проходе меняло бы
    // результат, и матрица расходилась бы с параллельной веткой.
    std::vector<double> row_k(n);
    std::vector<double> col_k(n);
    for (std::size_t k = 0; k < n; ++k) {
        for (std::size_t j = 0; j < n; ++j) {
            row_k[j] = dist[k][j];
        }
        for (std::size_t i = 0; i < n; ++i) {
            col_k[i] = dist[i][k];
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (col_k[i] == kInfinity) {
                continue;
            }
            const double dik = col_k[i];
            for (std::size_t j = 0; j < n; ++j) {
                if (row_k[j] == kInfinity) {
                    continue;
                }
                const double candidate = dik + row_k[j];
                if (candidate < dist[i][j]) {
                    dist[i][j] = candidate;
                }
            }
        }
    }
    return dist;
}

std::vector<std::vector<double>> Graph::floyd_warshall_parallel(std::size_t num_threads) const {
    auto dist = floyd_warshall_init();
    const std::size_t n = vertex_count_;
    if (n == 0) {
        return dist;
    }

    if (num_threads == 0) {
        num_threads = std::thread::hardware_concurrency();
        if (num_threads == 0) {
            num_threads = 1;
        }
    }
    num_threads = std::min(num_threads, n);

    // Буферы снимка строки/столбца k переиспользуются между итерациями.
    std::vector<double> row_k(n);
    std::vector<double> col_k(n);

    // На мелких графах накладные расходы на потоки больше выигрыша.
    constexpr std::size_t kParallelThreshold = 256;
    if (num_threads <= 1 || n < kParallelThreshold) {
        for (std::size_t k = 0; k < n; ++k) {
            // Снимок строки и столбца k нужен и здесь: при отрицательном цикле
            // dist[k][k] < 0, и чтение dist[i][k] уже после обновления в этом
            // проходе меняло бы результат — последовательная ветка расходилась
            // бы с параллельной на одном и том же входе.
            for (std::size_t j = 0; j < n; ++j) {
                row_k[j] = dist[k][j];
            }
            for (std::size_t i = 0; i < n; ++i) {
                col_k[i] = dist[i][k];
            }
            for (std::size_t i = 0; i < n; ++i) {
                if (col_k[i] == kInfinity) {
                    continue;
                }
                const double dik = col_k[i];
                for (std::size_t j = 0; j < n; ++j) {
                    if (row_k[j] == kInfinity) {
                        continue;
                    }
                    const double candidate = dik + row_k[j];
                    if (candidate < dist[i][j]) {
                        dist[i][j] = candidate;
                    }
                }
            }
        }
        return dist;
    }

#if defined(_OPENMP)
    const auto threads = static_cast<int>(num_threads);
#  pragma omp parallel num_threads(threads) shared(dist, row_k, col_k)
    {
        for (std::size_t k = 0; k < n; ++k) {
            // Снимок строки и столбца k убирает гонку с обновлением строки k.
#  pragma omp single
            {
                for (std::size_t j = 0; j < n; ++j) {
                    row_k[j] = dist[k][j];
                }
                for (std::size_t i = 0; i < n; ++i) {
                    col_k[i] = dist[i][k];
                }
            }
            // У single неявный барьер: снимок готов для всех потоков.
#  pragma omp for schedule(static)
            for (std::ptrdiff_t idx = 0; idx < static_cast<std::ptrdiff_t>(n); ++idx) {
                const auto i = static_cast<std::size_t>(idx);
                if (col_k[i] == kInfinity) {
                    continue;
                }
                const double dik = col_k[i];
                for (std::size_t j = 0; j < n; ++j) {
                    if (row_k[j] == kInfinity) {
                        continue;
                    }
                    const double candidate = dik + row_k[j];
                    if (candidate < dist[i][j]) {
                        dist[i][j] = candidate;
                    }
                }
            }
            // У omp for неявный барьер перед следующей итерацией k.
        }
    }
#else
    std::vector<std::thread> workers;
    workers.reserve(num_threads);
    const std::size_t chunk = (n + num_threads - 1) / num_threads;
    for (std::size_t k = 0; k < n; ++k) {
        for (std::size_t j = 0; j < n; ++j) {
            row_k[j] = dist[k][j];
        }
        for (std::size_t i = 0; i < n; ++i) {
            col_k[i] = dist[i][k];
        }

        workers.clear();
        for (std::size_t t = 0; t < num_threads; ++t) {
            const std::size_t begin = t * chunk;
            const std::size_t end = std::min(n, begin + chunk);
            if (begin >= end) {
                break;
            }
            workers.emplace_back([&, begin, end]() {
                for (std::size_t i = begin; i < end; ++i) {
                    if (col_k[i] == kInfinity) {
                        continue;
                    }
                    const double dik = col_k[i];
                    for (std::size_t j = 0; j < n; ++j) {
                        if (row_k[j] == kInfinity) {
                            continue;
                        }
                        const double candidate = dik + row_k[j];
                        if (candidate < dist[i][j]) {
                            dist[i][j] = candidate;
                        }
                    }
                }
            });
        }
        for (auto& worker : workers) {
            worker.join();
        }
    }
#endif
    return dist;
}

std::vector<DynamicBitset> Graph::floyd_warshall_bitset() const {
    const std::size_t n = vertex_count_;
    std::vector<DynamicBitset> reach(n, DynamicBitset(n));

    for (std::size_t i = 0; i < n; ++i) {
        reach[i].set(i);
    }
    for (std::size_t u = 0; u < n; ++u) {
        for (const auto& edge : adjacency_[u]) {
            reach[u].set(edge.to);
        }
    }
    for (std::size_t k = 0; k < n; ++k) {
        for (std::size_t i = 0; i < n; ++i) {
            if (reach[i].test(k)) {
                reach[i] |= reach[k];
            }
        }
    }
    return reach;
}

// ---------------------------------------------------------------------------
// Загрузка и экспорт
// ---------------------------------------------------------------------------

void Graph::load_from_csv(const std::string& filename) {
    std::ifstream file(filename);
    if (!file.is_open()) {
        throw std::runtime_error("could not open file: " + filename);
    }

    std::vector<Edge> edges;
    std::size_t max_index = 0;
    bool has_edges = false;
    std::string line;
    std::size_t line_no = 0;

    while (std::getline(file, line)) {
        ++line_no;
        const std::string trimmed = trim_left(line);
        if (trimmed.empty() || trimmed[0] == '#') {
            continue;
        }
        std::istringstream iss(trimmed);
        std::size_t from = 0;
        std::size_t to = 0;
        double weight = 0.0;
        if (!(iss >> from >> to >> weight)) {
            throw std::invalid_argument("malformed CSV at line " + std::to_string(line_no));
        }
        require_finite_weight(weight);
        edges.push_back({from, to, weight});
        max_index = std::max({max_index, from, to});
        has_edges = true;
    }

    if (has_edges && max_index > kMaxLoadedVertexIndex) {
        throw std::invalid_argument("vertex index in file is too large");
    }
    const std::size_t required = has_edges ? max_index + 1 : 0;
    while (vertex_count_ < required) {
        add_vertex();
    }
    for (const auto& edge : edges) {
        add_edge(edge);
    }
}

void Graph::load_from_json(const std::string& filename) {
    std::ifstream file(filename);
    if (!file.is_open()) {
        throw std::runtime_error("could not open file: " + filename);
    }

    nlohmann::json document;
    try {
        file >> document;
    } catch (const nlohmann::json::exception& error) {
        throw std::invalid_argument(std::string("invalid JSON: ") + error.what());
    }

    const nlohmann::json* items = nullptr;
    if (document.is_array()) {
        items = &document;
    } else if (document.is_object() && document.contains("edges")) {
        items = &document.at("edges");
    } else {
        throw std::invalid_argument("JSON must be an array or contain an \"edges\" array");
    }

    std::vector<Edge> edges;
    std::size_t max_index = 0;
    bool has_edges = false;
    for (const auto& item : *items) {
        try {
            Edge edge{item.at("from").get<std::size_t>(),
                      item.at("to").get<std::size_t>(),
                      item.at("weight").get<double>()};
            require_finite_weight(edge.weight);
            edges.push_back(edge);
            max_index = std::max({max_index, edge.from, edge.to});
            has_edges = true;
        } catch (const nlohmann::json::exception& error) {
            throw std::invalid_argument(std::string("invalid edge entry: ") + error.what());
        }
    }

    if (has_edges && max_index > kMaxLoadedVertexIndex) {
        throw std::invalid_argument("vertex index in file is too large");
    }
    const std::size_t required = has_edges ? max_index + 1 : 0;
    while (vertex_count_ < required) {
        add_vertex();
    }
    for (const auto& edge : edges) {
        add_edge(edge);
    }
}

std::string Graph::to_dot() const {
    std::ostringstream out;
    out << "digraph G {\n";
    for (std::size_t i = 0; i < vertex_count_; ++i) {
        out << "  " << i << ";\n";
    }
    for (std::size_t u = 0; u < vertex_count_; ++u) {
        for (const auto& edge : adjacency_[u]) {
            out << "  " << u << " -> " << edge.to << " [label=\"" << edge.weight << "\"];\n";
        }
    }
    out << "}\n";
    return out.str();
}

// ---------------------------------------------------------------------------
// Кэширование
// ---------------------------------------------------------------------------

void Graph::enable_caching(bool enable) {
    caching_enabled_ = enable;
    if (!enable) {
        clear_cache();
    }
}

void Graph::clear_cache() {
    distance_cache_.clear();
}

// ---------------------------------------------------------------------------
// Предвыделение памяти
// ---------------------------------------------------------------------------

void Graph::reserve(std::size_t vertices, std::size_t edges) {
    adjacency_.reserve(vertices);
    if (vertices == 0) {
        return;
    }
    // Округление вверх: на N вершин и E рёбер в среднем нужно не меньше
    // ceil(E / N) слотов, иначе reserve систематически недодаёт память.
    const std::size_t per_vertex = edges / vertices + (edges % vertices != 0 ? 1 : 0);
    reserve_edges_per_vertex_ = std::max(reserve_edges_per_vertex_, per_vertex);
    for (auto& edges_of_vertex : adjacency_) {
        edges_of_vertex.reserve(reserve_edges_per_vertex_);
    }
}

// ---------------------------------------------------------------------------
// Статистика
// ---------------------------------------------------------------------------

GraphStats Graph::get_stats() const {
    GraphStats stats;
    const std::size_t n = vertex_count_;
    if (n == 0) {
        return stats;
    }

    std::size_t total_degree = 0;
    for (const auto& edges : adjacency_) {
        stats.max_degree = std::max(stats.max_degree, edges.size());
        total_degree += edges.size();
    }
    stats.avg_degree = static_cast<double>(total_degree) / static_cast<double>(n);

    // Слабая связность: рёбра трактуются как неориентированные.
    std::vector<std::vector<std::size_t>> undirected(n);
    for (std::size_t u = 0; u < n; ++u) {
        for (const auto& edge : adjacency_[u]) {
            undirected[u].push_back(edge.to);
            undirected[edge.to].push_back(u);
        }
    }

    std::vector<bool> visited(n, false);
    std::size_t components = 0;
    for (std::size_t start = 0; start < n; ++start) {
        if (visited[start]) {
            continue;
        }
        ++components;
        std::vector<std::size_t> stack{start};
        visited[start] = true;
        while (!stack.empty()) {
            const std::size_t vertex = stack.back();
            stack.pop_back();
            for (const std::size_t neighbor : undirected[vertex]) {
                if (!visited[neighbor]) {
                    visited[neighbor] = true;
                    stack.push_back(neighbor);
                }
            }
        }
    }

    stats.connected_components = components;
    stats.is_connected = (components == 1);
    return stats;
}

// ---------------------------------------------------------------------------
// Профилирование
// ---------------------------------------------------------------------------

std::size_t Graph::get_current_memory_usage() const {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                             sizeof(counters)) != 0) {
        return static_cast<std::size_t>(counters.WorkingSetSize);
    }
    return 0;
#elif defined(__linux__)
    std::ifstream statm("/proc/self/statm");
    std::size_t total_pages = 0;
    std::size_t resident_pages = 0;
    if (statm >> total_pages >> resident_pages) {
        const long page_size = ::sysconf(_SC_PAGESIZE);
        if (page_size > 0) {
            return resident_pages * static_cast<std::size_t>(page_size);
        }
    }
    return 0;
#else
    // На прочих платформах замера нет: возвращаем 0, это не «нулевая память».
    return 0;
#endif
}

ProfilingResult Graph::profile_operation(const std::string& name,
                                         const std::function<void()>& operation) const {
    const auto start_time = std::chrono::steady_clock::now();
    const std::size_t start_memory = get_current_memory_usage();
    operation();
    const auto end_time = std::chrono::steady_clock::now();
    const std::size_t end_memory = get_current_memory_usage();

    const std::size_t memory_delta =
        end_memory > start_memory ? end_memory - start_memory : 0;
    ProfilingResult result{
        name,
        std::chrono::duration_cast<std::chrono::nanoseconds>(end_time - start_time),
        memory_delta,
    };
    profiling_results_.push_back(result);
    ++total_operations_;
    peak_memory_delta_ = std::max(peak_memory_delta_, memory_delta);
    return result;
}

PerformanceStats Graph::get_performance_stats() const {
    PerformanceStats stats;
    stats.operation_times = profiling_results_;
    stats.total_operations = total_operations_;
    stats.peak_memory_delta = peak_memory_delta_;
    if (!profiling_results_.empty()) {
        long double total_ns = 0.0;
        for (const auto& result : profiling_results_) {
            total_ns += static_cast<long double>(result.duration.count());
        }
        stats.average_duration_ns =
            static_cast<double>(total_ns / static_cast<long double>(profiling_results_.size()));
    }
    return stats;
}

void Graph::reset_performance_stats() {
    profiling_results_.clear();
    total_operations_ = 0;
    peak_memory_delta_ = 0;
}

}  // namespace routing
