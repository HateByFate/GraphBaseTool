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

// Двоичная куча с индексированным доступом для Дейкстры: decrease-key вместо
// ленивого удаления. Вершина лежит в куче не больше одного раза, поэтому память
// O(V), а не O(E), и лишние pop() не тратятся на устаревшие записи.
//
// Ключ вершины — её текущее расстояние: отдельного массива ключей нет, куча
// читает distances[vertex], поэтому дополнительных 8 байт на вершину тоже нет.
class IndexedMinHeap {
public:
    IndexedMinHeap(std::size_t vertices, const std::vector<double>& keys)
        : keys_(keys), heap_(vertices), position_(vertices, kNotInHeap) {}

    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

    // Вставка вершины или уменьшение ключа уже лежащей в куче.
    void push_or_decrease(std::size_t vertex) {
        std::size_t index = position_[vertex];
        if (index == kNotInHeap) {
            index = size_;
            ++size_;
        }
        // Подъём «дыркой»: элемент не переставляется на каждом уровне, а
        // сдвигаются только родители; вершина встаёт один раз в конце.
        while (index > 0) {
            const std::size_t parent = (index - 1) / 2;
            if (keys_[heap_[parent]] <= keys_[vertex]) {
                break;
            }
            heap_[index] = heap_[parent];
            position_[heap_[index]] = index;
            index = parent;
        }
        heap_[index] = vertex;
        position_[vertex] = index;
    }

    [[nodiscard]] std::size_t pop_min() {
        const std::size_t top = heap_[0];
        position_[top] = kNotInHeap;
        --size_;
        if (size_ == 0) {
            return top;
        }
        const std::size_t last = heap_[size_];
        std::size_t index = 0;
        for (;;) {
            const std::size_t left = 2 * index + 1;
            if (left >= size_) {
                break;
            }
            const std::size_t right = left + 1;
            std::size_t smallest = left;
            if (right < size_ && keys_[heap_[right]] < keys_[heap_[left]]) {
                smallest = right;
            }
            if (keys_[heap_[smallest]] >= keys_[last]) {
                break;
            }
            heap_[index] = heap_[smallest];
            position_[heap_[index]] = index;
            index = smallest;
        }
        heap_[index] = last;
        position_[last] = index;
        return top;
    }

private:
    static constexpr std::size_t kNotInHeap = std::numeric_limits<std::size_t>::max();

    const std::vector<double>& keys_;
    std::vector<std::size_t> heap_;      // позиция в куче -> вершина
    std::vector<std::size_t> position_;  // вершина -> позиция в куче
    std::size_t size_ = 0;
};

std::string trim_left(const std::string& line) {
    const auto first = std::find_if_not(line.begin(), line.end(), [](unsigned char c) {
        return std::isspace(c) != 0;
    });
    return std::string(first, line.end());
}

// ---------------------------------------------------------------------------
// DOT: подмножество Graphviz, достаточное, чтобы читать собственный to_dot()
// ---------------------------------------------------------------------------
// Поддерживается только `digraph`: вершины-идентификаторы (числа, имена,
// строки в кавычках), цепочки `a -> b -> c`, атрибуты `[weight=2.5]`
// (`label` — синоним, как в экспорте), комментарии `//`, `/* */`, `#`.
// Неориентированный `graph`, `--` и подграфы — ошибка входных данных:
// молча угадывать направление рёбер хуже, чем отказаться.

enum class DotTokenType {
    identifier,
    arrow,
    dash_dash,
    lbrace,
    rbrace,
    lbracket,
    rbracket,
    semicolon,
    comma,
    equals,
    end,
};

struct DotToken {
    DotTokenType type = DotTokenType::end;
    std::string text;
    std::size_t line = 0;
    // Ключевые слова (digraph, graph, node, edge, subgraph) распознаются
    // только среди неквотированных идентификаторов: `"edge"` — это вершина.
    bool quoted = false;
};

bool is_dot_name_char(unsigned char c) {
    // Байты ≥ 0x80 — часть UTF-8, поэтому кириллица в имени вершины проходит;
    // иначе любой файл с не-ASCII именем падал бы на «неожиданном символе».
    return std::isalnum(c) != 0 || c == '_' || c == '.' || c >= 0x80;
}

std::vector<DotToken> dot_tokenize(const std::string& source, const std::string& filename) {
    std::vector<DotToken> tokens;
    std::size_t line = 1;
    std::size_t pos = 0;

    // BOM от редакторов Windows — не часть DOT: иначе первый токен не
    // распознаётся как `digraph`.
    if (source.size() >= 3 && static_cast<unsigned char>(source[0]) == 0xEF &&
        static_cast<unsigned char>(source[1]) == 0xBB &&
        static_cast<unsigned char>(source[2]) == 0xBF) {
        pos = 3;
    }

    const auto fail_at = [&](std::size_t at_line, const std::string& message) {
        throw std::invalid_argument(filename + ":" + std::to_string(at_line) + ": " + message);
    };
    const auto push = [&](DotTokenType type) {
        tokens.push_back(DotToken{type, {}, line, false});
    };

    while (pos < source.size()) {
        const unsigned char c = static_cast<unsigned char>(source[pos]);

        if (c == '\n') {
            ++line;
            ++pos;
            continue;
        }
        if (std::isspace(c) != 0) {
            ++pos;
            continue;
        }
        if (c == '#' || (c == '/' && pos + 1 < source.size() && source[pos + 1] == '/')) {
            while (pos < source.size() && source[pos] != '\n') {
                ++pos;
            }
            continue;
        }
        if (c == '/' && pos + 1 < source.size() && source[pos + 1] == '*') {
            pos += 2;
            bool closed = false;
            while (pos < source.size()) {
                if (source[pos] == '\n') {
                    ++line;
                }
                if (source[pos] == '*' && pos + 1 < source.size() && source[pos + 1] == '/') {
                    pos += 2;
                    closed = true;
                    break;
                }
                ++pos;
            }
            if (!closed) {
                fail_at(line, "незакрытый комментарий /*");
            }
            continue;
        }

        switch (c) {
            case '{': push(DotTokenType::lbrace); ++pos; continue;
            case '}': push(DotTokenType::rbrace); ++pos; continue;
            case '[': push(DotTokenType::lbracket); ++pos; continue;
            case ']': push(DotTokenType::rbracket); ++pos; continue;
            case ';': push(DotTokenType::semicolon); ++pos; continue;
            case ',': push(DotTokenType::comma); ++pos; continue;
            case '=': push(DotTokenType::equals); ++pos; continue;
            case ':': fail_at(line, "порты вершин (a:port) не поддерживаются"); break;
            default: break;
        }

        if (c == '-' && pos + 1 < source.size()) {
            if (source[pos + 1] == '>') {
                push(DotTokenType::arrow);
                pos += 2;
                continue;
            }
            if (source[pos + 1] == '-') {
                push(DotTokenType::dash_dash);
                pos += 2;
                continue;
            }
        }
        if (c == '"') {
            ++pos;
            std::string text;
            bool closed = false;
            while (pos < source.size()) {
                const char ch = source[pos];
                if (ch == '"') {
                    ++pos;
                    closed = true;
                    break;
                }
                if (ch == '\n') {
                    fail_at(line, "перевод строки внутри строкового литерала");
                }
                if (ch == '\\' && pos + 1 < source.size()) {
                    // Экранируем только кавычку и обратный слэш: остальные
                    // правила Graphviz на имена вершин не влияют.
                    const char escaped = source[pos + 1];
                    if (escaped == '"' || escaped == '\\') {
                        text.push_back(escaped);
                    } else {
                        text.push_back(ch);
                        text.push_back(escaped);
                    }
                    pos += 2;
                    continue;
                }
                text.push_back(ch);
                ++pos;
            }
            if (!closed) {
                fail_at(line, "незакрытая строка");
            }
            tokens.push_back(DotToken{DotTokenType::identifier, std::move(text), line, true});
            continue;
        }

        const auto* next = pos + 1 < source.size() ? &source[pos + 1] : nullptr;
        const bool number_start =
            std::isdigit(c) != 0 || c == '.' ||
            (c == '-' && next != nullptr &&
             (std::isdigit(static_cast<unsigned char>(*next)) != 0 || *next == '.'));

        if (number_start) {
            const std::size_t begin = pos;
            ++pos;
            while (pos < source.size()) {
                const unsigned char digit = static_cast<unsigned char>(source[pos]);
                if (std::isdigit(digit) != 0 || digit == '.') {
                    ++pos;
                    continue;
                }
                if (digit == 'e' || digit == 'E') {
                    ++pos;
                    // Знак экспоненты — только сразу после e/E, иначе `1->2`
                    // съело бы дефис стрелки в число.
                    if (pos < source.size() && (source[pos] == '+' || source[pos] == '-')) {
                        ++pos;
                    }
                    continue;
                }
                break;
            }
            tokens.push_back(
                DotToken{DotTokenType::identifier, source.substr(begin, pos - begin), line, false});
            continue;
        }

        if (is_dot_name_char(c)) {
            const std::size_t begin = pos;
            while (pos < source.size() &&
                   is_dot_name_char(static_cast<unsigned char>(source[pos]))) {
                ++pos;
            }
            tokens.push_back(
                DotToken{DotTokenType::identifier, source.substr(begin, pos - begin), line, false});
            continue;
        }

        fail_at(line, std::string("неожиданный символ '") + static_cast<char>(c) + "'");
    }

    tokens.push_back(DotToken{DotTokenType::end, {}, line, false});
    return tokens;
}

// Неотрицательное целое из имени вершины; nullopt — имя не числовое.
std::optional<std::size_t> parse_vertex_index(const std::string& text) {
    if (text.empty()) {
        return std::nullopt;
    }
    std::size_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const std::size_t digit = static_cast<std::size_t>(c - '0');
        if (value > (std::numeric_limits<std::size_t>::max() - digit) / 10) {
            return std::numeric_limits<std::size_t>::max();
        }
        value = value * 10 + digit;
    }
    return value;
}

// Конечное число из текста атрибута; nullopt — не число или не конечно.
std::optional<double> parse_edge_weight(const std::string& text) {
    if (text.empty()) {
        return std::nullopt;
    }
    std::size_t consumed = 0;
    double value = 0.0;
    try {
        value = std::stod(text, &consumed);
    } catch (const std::exception&) {
        return std::nullopt;
    }
    if (consumed != text.size() || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

struct DotAttributes {
    std::optional<double> weight;
    // to_dot() пишет вес в label; в чужих файлах label часто текст, поэтому
    // нечисловой label молча игнорируется, а нечисловой weight — ошибка.
    std::optional<double> label;
};

struct DotStatement {
    // Один элемент — объявление вершины, два и больше — цепочка рёбер.
    std::vector<std::string> vertices;
    DotAttributes attributes;
};

class DotParser {
public:
    DotParser(std::vector<DotToken> tokens, std::string filename)
        : filename_(std::move(filename)), tokens_(std::move(tokens)) {}

    std::vector<DotStatement> parse() {
        if (is_keyword("strict")) {
            advance();
        }
        if (is_keyword("graph")) {
            fail("неориентированный graph не поддерживается: нужен digraph");
        }
        if (!is_keyword("digraph")) {
            fail("ожидался 'digraph'");
        }
        advance();
        if (peek().type == DotTokenType::identifier) {
            advance();  // имя графа не используется
        }
        expect(DotTokenType::lbrace, "ожидался '{'");

        std::vector<DotStatement> statements;
        while (peek().type != DotTokenType::rbrace) {
            if (peek().type == DotTokenType::end) {
                fail("неожиданный конец файла: пропущена '}'");
            }
            if (peek().type == DotTokenType::semicolon) {
                advance();
                continue;
            }
            if (peek().type != DotTokenType::identifier) {
                fail("ожидался идентификатор вершины");
            }
            if (is_keyword("subgraph")) {
                fail("подграфы (subgraph) не поддерживаются");
            }
            if (is_keyword("graph") || is_keyword("node") || is_keyword("edge")) {
                // Атрибуты по умолчанию для графа/узлов/рёбер. Вес в них не
                // применяем: молча подменять веса рёбер — хуже, чем отказаться.
                const std::size_t line = peek().line;
                advance();
                if (parse_attributes().weight) {
                    fail_at(line,
                            "вес в атрибутах по умолчанию не поддерживается: "
                            "задайте weight на ребре");
                }
                if (peek().type == DotTokenType::semicolon) {
                    advance();
                }
                continue;
            }

            DotStatement statement;
            statement.vertices.push_back(take_identifier());
            while (peek().type == DotTokenType::arrow) {
                advance();
                statement.vertices.push_back(take_identifier());
            }
            if (peek().type == DotTokenType::dash_dash) {
                fail("неориентированное ребро '--': поддерживается только '->'");
            }
            statement.attributes = parse_attributes();
            statements.push_back(std::move(statement));
            if (peek().type == DotTokenType::semicolon) {
                advance();
            }
        }
        advance();  // '}'
        if (peek().type == DotTokenType::semicolon) {
            advance();
        }
        if (peek().type != DotTokenType::end) {
            fail("лишние данные после '}'");
        }
        return statements;
    }

private:
    const DotToken& peek(std::size_t offset = 0) const {
        const std::size_t index = std::min(pos_ + offset, tokens_.size() - 1);
        return tokens_[index];
    }

    void advance() {
        if (pos_ + 1 < tokens_.size()) {
            ++pos_;
        }
    }

    bool is_keyword(const std::string& text) const {
        return peek().type == DotTokenType::identifier && !peek().quoted &&
               peek().text == text;
    }

    [[noreturn]] void fail_at(std::size_t line, const std::string& message) const {
        throw std::invalid_argument(filename_ + ":" + std::to_string(line) + ": " + message);
    }

    [[noreturn]] void fail(const std::string& message) const { fail_at(peek().line, message); }

    void expect(DotTokenType type, const std::string& message) {
        if (peek().type != type) {
            fail(message);
        }
        advance();
    }

    std::string take_identifier() {
        if (peek().type != DotTokenType::identifier) {
            fail("ожидался идентификатор вершины или вес");
        }
        std::string text = peek().text;
        advance();
        return text;
    }

    DotAttributes parse_attributes() {
        DotAttributes attributes;
        while (peek().type == DotTokenType::lbracket) {
            advance();
            while (peek().type != DotTokenType::rbracket) {
                if (peek().type == DotTokenType::end) {
                    fail("незакрытый список атрибутов '['");
                }
                if (peek().type == DotTokenType::comma || peek().type == DotTokenType::semicolon) {
                    advance();
                    continue;
                }
                const std::size_t line = peek().line;
                const std::string key = take_identifier();
                if (peek().type != DotTokenType::equals) {
                    continue;  // ключ без значения, например `shape=box` съеден выше
                }
                advance();
                const std::string value = take_identifier();
                if (key == "weight") {
                    const auto parsed = parse_edge_weight(value);
                    if (!parsed) {
                        fail_at(line, "вес ребра должен быть конечным числом, получено '" +
                                          value + "'");
                    }
                    attributes.weight = parsed;
                } else if (key == "label") {
                    attributes.label = parse_edge_weight(value);
                }
            }
            advance();  // ']'
        }
        return attributes;
    }

    std::string filename_;
    std::vector<DotToken> tokens_;
    std::size_t pos_ = 0;
};

void build_graph_from_dot(Graph& graph, const std::vector<DotStatement>& statements) {
    std::vector<std::string> names;
    std::unordered_map<std::string, std::size_t> positions;
    for (const auto& statement : statements) {
        for (const auto& name : statement.vertices) {
            if (positions.emplace(name, names.size()).second) {
                names.push_back(name);
            }
        }
    }

    // Числовое имя — это индекс вершины (как в JSON/CSV и собственном to_dot).
    // Нечисловые имена получают новые индексы после последнего числового и
    // после уже существующих вершин: `5 -> a` даёт ребро 5 -> 6, а загрузка в
    // непустой граф не переиспользует чужие вершины.
    std::vector<std::optional<std::size_t>> indices(names.size());
    std::size_t max_numeric = 0;
    bool has_numeric = false;
    for (std::size_t i = 0; i < names.size(); ++i) {
        indices[i] = parse_vertex_index(names[i]);
        if (!indices[i]) {
            continue;
        }
        if (*indices[i] > kMaxLoadedVertexIndex) {
            throw std::invalid_argument("vertex index in DOT is too large");
        }
        max_numeric = std::max(max_numeric, *indices[i]);
        has_numeric = true;
    }

    std::size_t next_index = std::max(graph.vertex_count(), has_numeric ? max_numeric + 1 : 0);
    for (auto& index : indices) {
        if (index) {
            continue;
        }
        if (next_index > kMaxLoadedVertexIndex) {
            throw std::invalid_argument("vertex index in DOT is too large");
        }
        index = next_index;
        ++next_index;
    }

    std::size_t required = graph.vertex_count();
    for (const auto& index : indices) {
        required = std::max(required, *index + 1);
    }
    while (graph.vertex_count() < required) {
        graph.add_vertex();
    }

    const auto index_of = [&](const std::string& name) {
        return *indices[positions.at(name)];
    };
    for (const auto& statement : statements) {
        const double weight =
            statement.attributes.weight.value_or(statement.attributes.label.value_or(1.0));
        for (std::size_t i = 1; i < statement.vertices.size(); ++i) {
            graph.add_edge(index_of(statement.vertices[i - 1]), index_of(statement.vertices[i]),
                           weight);
        }
    }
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
    // Счётчик ведётся при мутациях, поэтому проверка O(1) и не требует
    // сканирования рёбер на каждом вызове.
    if (negative_edge_count_ != 0) {
        throw std::invalid_argument(
            "negative edge weight is not supported by this algorithm");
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
        if (it->weight < 0.0) {
            --negative_edge_count_;
        }
        it->weight = weight;
    } else {
        edges.push_back({to, weight});
        ++edge_count_;
    }
    if (weight < 0.0) {
        ++negative_edge_count_;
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
    if (it->weight < 0.0) {
        --negative_edge_count_;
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
    if (it->weight < 0.0) {
        --negative_edge_count_;
    }
    it->weight = weight;
    if (weight < 0.0) {
        ++negative_edge_count_;
    }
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

    // Ключи кучи — сами расстояния: отдельного массива ключей нет.
    IndexedMinHeap queue(n, distances);
    queue.push_or_decrease(start);

    while (!queue.empty()) {
        const std::size_t vertex = queue.pop_min();
        const double distance = distances[vertex];
        for (const auto& edge : adjacency_[vertex]) {
            const double candidate = distance + edge.weight;
            if (candidate < distances[edge.to]) {
                distances[edge.to] = candidate;
                queue.push_or_decrease(edge.to);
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

namespace {

// Снимок строки и столбца k. Нужен всегда: при отрицательном цикле
// (dist[k][k] < 0) чтение dist[i][k] уже после обновления в этом же проходе
// меняло бы результат, и последовательная ветка расходилась бы с параллельной.
void floyd_warshall_snapshot(const std::vector<std::vector<double>>& dist, std::size_t k,
                             std::vector<double>& row_k, std::vector<double>& col_k) {
    const std::size_t n = dist.size();
    for (std::size_t j = 0; j < n; ++j) {
        row_k[j] = dist[k][j];
    }
    for (std::size_t i = 0; i < n; ++i) {
        col_k[i] = dist[i][k];
    }
}

// Релаксация одной строки i по готовому снимку. Именно строка, а не диапазон:
// с диапазоном [begin, end) компилятор не поднимает указатель на dist[i] из
// внутреннего цикла, и параллельная ветка на разреженных графах теряет ~40%.
void floyd_warshall_relax_row(std::vector<std::vector<double>>& dist,
                              const std::vector<double>& row_k,
                              const std::vector<double>& col_k,
                              std::size_t i) {
    const double dik = col_k[i];
    if (dik == kInfinity) {
        return;
    }
    // Ветвления в горячем цикле нет: dik + inf == inf, а min(inf, inf) == inf,
    // поэтому пропускать недостижимые пары не нужно. Простой цикл по строке
    // компилятор векторизует (minpd), и он быстрее ветки на каждой паре — даже
    // на разреженных графах, где раньше срабатывал `continue`.
    double* row = dist[i].data();
    const double* k_row = row_k.data();
    const std::size_t n = row_k.size();
    for (std::size_t j = 0; j < n; ++j) {
        const double candidate = dik + k_row[j];
        row[j] = candidate < row[j] ? candidate : row[j];
    }
}

// Релаксация строк [begin, end): последовательный проход по строкам.
// Диапазоны строк не пересекаются, поэтому функцию можно звать из потоков.
void floyd_warshall_relax_rows(std::vector<std::vector<double>>& dist,
                               const std::vector<double>& row_k,
                               const std::vector<double>& col_k,
                               std::size_t begin, std::size_t end) {
    for (std::size_t i = begin; i < end; ++i) {
        floyd_warshall_relax_row(dist, row_k, col_k, i);
    }
}

}  // namespace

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

    std::vector<double> row_k(n);
    std::vector<double> col_k(n);
    for (std::size_t k = 0; k < n; ++k) {
        floyd_warshall_snapshot(dist, k, row_k, col_k);
        floyd_warshall_relax_rows(dist, row_k, col_k, 0, n);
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
            floyd_warshall_snapshot(dist, k, row_k, col_k);
            floyd_warshall_relax_rows(dist, row_k, col_k, 0, n);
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
                floyd_warshall_snapshot(dist, k, row_k, col_k);
            }
            // У single неявный барьер: снимок готов для всех потоков.
#  pragma omp for schedule(static)
            for (std::ptrdiff_t idx = 0; idx < static_cast<std::ptrdiff_t>(n); ++idx) {
                const auto i = static_cast<std::size_t>(idx);
                floyd_warshall_relax_row(dist, row_k, col_k, i);
            }
            // У omp for неявный барьер перед следующей итерацией k.
        }
    }
#else
    std::vector<std::thread> workers;
    workers.reserve(num_threads);
    const std::size_t chunk = (n + num_threads - 1) / num_threads;
    for (std::size_t k = 0; k < n; ++k) {
        floyd_warshall_snapshot(dist, k, row_k, col_k);

        workers.clear();
        for (std::size_t t = 0; t < num_threads; ++t) {
            const std::size_t begin = t * chunk;
            const std::size_t end = std::min(n, begin + chunk);
            if (begin >= end) {
                break;
            }
            workers.emplace_back([&, begin, end]() {
                floyd_warshall_relax_rows(dist, row_k, col_k, begin, end);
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

void Graph::load_from_dot(const std::string& filename) {
    std::ifstream file(filename, std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("could not open file: " + filename);
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (file.bad()) {
        throw std::runtime_error("could not read file: " + filename);
    }

    DotParser parser(dot_tokenize(buffer.str(), filename), filename);
    build_graph_from_dot(*this, parser.parse());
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
