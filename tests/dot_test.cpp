#include <GraphBaseTool/graph.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>

using routing::Graph;

namespace {

std::filesystem::path unique_temp_path(const std::string& stem, const std::string& ext) {
    static std::atomic<std::size_t> counter{0};
    return std::filesystem::temp_directory_path() /
           (stem + "_" + std::to_string(counter.fetch_add(1)) + ext);
}

// Владеет временным файлом: удаляет его при выходе, в том числе после REQUIRE.
struct TempFile {
    explicit TempFile(std::filesystem::path file_path) : path(std::move(file_path)) {}
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
    ~TempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }

    std::filesystem::path path;
};

Graph load_dot_text(const std::string& text) {
    const TempFile file{unique_temp_path("graphbase_dot", ".dot")};
    {
        std::ofstream out(file.path, std::ios::binary);
        out << text;
    }
    Graph graph;
    graph.load_from_dot(file.path.string());
    return graph;
}

}  // namespace

TEST_CASE("DOT loader reads chains, weights and quoted names", "[dot][io]") {
    const Graph graph = load_dot_text(R"DOT(
        // строчный комментарий
        digraph demo {
            # и ещё один
            /* блочный
               комментарий */
            "start" -> middle [weight=2.5];
            middle -> "finish" [label="1.5"];
            start -> finish [weight=10];
        }
    )DOT");

    REQUIRE(graph.vertex_count() == 3);
    REQUIRE(graph.edge_count() == 3);
    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(2.5));
    REQUIRE(*graph.get_edge_weight(1, 2) == Catch::Approx(1.5));
    REQUIRE(*graph.get_edge_weight(0, 2) == Catch::Approx(10.0));
}

TEST_CASE("DOT chain applies one attribute list to every edge", "[dot][io]") {
    const Graph graph = load_dot_text("digraph { a -> b -> c [weight=2]; }");

    REQUIRE(graph.vertex_count() == 3);
    REQUIRE(graph.edge_count() == 2);
    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(2.0));
    REQUIRE(*graph.get_edge_weight(1, 2) == Catch::Approx(2.0));
    REQUIRE_FALSE(graph.has_edge(0, 2));
}

TEST_CASE("DOT defaults: missing attributes mean weight 1", "[dot][io]") {
    const Graph graph = load_dot_text("digraph { a -> b; b -> c [label=\"latency\"]; }");

    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(1.0));
    // Нечисловой label — текст для отображения, а не вес.
    REQUIRE(*graph.get_edge_weight(1, 2) == Catch::Approx(1.0));
}

TEST_CASE("DOT keeps negative weights for Bellman-Ford", "[dot][io]") {
    const Graph graph = load_dot_text("digraph { a -> b [weight=-2.5]; }");
    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(-2.5));
}

TEST_CASE("DOT numeric names are vertex indices", "[dot][io]") {
    // Имена без кавычек и с кавычками трактуются одинаково.
    const Graph graph = load_dot_text("digraph { 5 -> \"0\" [weight=3]; 2; }");

    REQUIRE(graph.vertex_count() == 6);
    REQUIRE(graph.edge_count() == 1);
    REQUIRE(*graph.get_edge_weight(5, 0) == Catch::Approx(3.0));
}

TEST_CASE("DOT mixed names: numbers keep indices, names get new ones", "[dot][io]") {
    const Graph graph = load_dot_text("digraph { 5 -> a; a -> b; }");

    // `a` и `b` не переиспользуют индексы 0/1: они идут после последнего
    // числового (5), поэтому рёбра получаются 5 -> 6 и 6 -> 7.
    REQUIRE(graph.vertex_count() == 8);
    REQUIRE(graph.edge_count() == 2);
    REQUIRE(graph.has_edge(5, 6));
    REQUIRE(graph.has_edge(6, 7));
    REQUIRE_FALSE(graph.has_edge(0, 1));
}

TEST_CASE("DOT rejects huge numeric names even when names are mixed", "[dot][io][validation]") {
    REQUIRE_THROWS_AS(load_dot_text("digraph { 0 -> 20000000; }"), std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("digraph { 20000000 -> a; }"), std::invalid_argument);
    // Переполнение size_t — тоже «слишком большой индекс», а не имя вершины.
    REQUIRE_THROWS_AS(load_dot_text("digraph { 0 -> 99999999999999999999999; }"),
                      std::invalid_argument);
}

TEST_CASE("DOT node statements declare isolated vertices", "[dot][io]") {
    const Graph graph = load_dot_text("digraph { a; b; a -> b [weight=4]; }");
    REQUIRE(graph.vertex_count() == 2);
    REQUIRE(graph.edge_count() == 1);

    const Graph numeric = load_dot_text("digraph { 0; 1; 2; }");
    REQUIRE(numeric.vertex_count() == 3);
    REQUIRE(numeric.edge_count() == 0);
}

TEST_CASE("DOT empty graph and empty body are valid", "[dot][io][edge-cases]") {
    REQUIRE(load_dot_text("digraph {}").vertex_count() == 0);
    REQUIRE(load_dot_text("strict digraph named { ; }").vertex_count() == 0);
}

TEST_CASE("DOT round-trips through to_dot", "[dot][io]") {
    Graph original;
    for (int i = 0; i < 4; ++i) {
        original.add_vertex();
    }
    original.add_edge({0, 1, 2.5});
    original.add_edge({1, 2, 0.0});
    original.add_edge({2, 3, 1e-3});

    const Graph restored = load_dot_text(original.to_dot());

    REQUIRE(restored.vertex_count() == original.vertex_count());
    REQUIRE(restored.edge_count() == original.edge_count());
    for (std::size_t from = 0; from < original.vertex_count(); ++from) {
        for (std::size_t to = 0; to < original.vertex_count(); ++to) {
            const auto expected = original.get_edge_weight(from, to);
            const auto actual = restored.get_edge_weight(from, to);
            REQUIRE(expected.has_value() == actual.has_value());
            if (expected) {
                REQUIRE(*actual == Catch::Approx(*expected));
            }
        }
    }
}

TEST_CASE("DOT rejects undirected input", "[dot][io][validation]") {
    REQUIRE_THROWS_AS(load_dot_text("graph { a -- b; }"), std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("digraph { a -- b; }"), std::invalid_argument);
}

TEST_CASE("DOT rejects unsupported and malformed constructs", "[dot][io][validation]") {
    // Подграфы, порты вершин и мусор после закрывающей скобки.
    REQUIRE_THROWS_AS(load_dot_text("digraph { subgraph cluster { a -> b; } }"),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("digraph { a:port -> b; }"), std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("digraph { a -> b; } extra"), std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("digraph { a -> b;"), std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("not a graph"), std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text(""), std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("digraph { \"unterminated -> b; }"), std::invalid_argument);
}

TEST_CASE("DOT rejects non-finite or non-numeric weight", "[dot][io][validation]") {
    REQUIRE_THROWS_AS(load_dot_text("digraph { a -> b [weight=abc]; }"), std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("digraph { a -> b [weight=inf]; }"), std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("digraph { a -> b [weight=nan]; }"), std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("digraph { a -> b [weight=1.5.5]; }"), std::invalid_argument);
}

TEST_CASE("DOT loader reports missing file", "[dot][io][validation]") {
    Graph graph;
    REQUIRE_THROWS_AS(graph.load_from_dot("/nonexistent/path.dot"), std::runtime_error);
}

TEST_CASE("DOT quoted keywords are ordinary vertex names", "[dot][io]") {
    const Graph graph = load_dot_text(R"(digraph { "edge" -> "node" [weight=2]; })");

    REQUIRE(graph.vertex_count() == 2);
    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(2.0));
}

TEST_CASE("DOT accepts BOM and UTF-8 names", "[dot][io]") {
    // BOM — наследие редакторов Windows, кириллица — обычное имя вершины.
    const std::string with_bom = "\xEF\xBB\xBF" "digraph { Москва -> Тверь [weight=180]; }";
    const Graph graph = load_dot_text(with_bom);

    REQUIRE(graph.vertex_count() == 2);
    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(180.0));
}

TEST_CASE("DOT parses unquoted exponent weights", "[dot][io]") {
    const Graph graph = load_dot_text("digraph { a -> b [weight=1e-3]; }");
    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(0.001));
}

TEST_CASE("DOT does not require spaces around the arrow", "[dot][io]") {
    const Graph graph = load_dot_text("digraph{1->2;2->0[weight=2.5];}");

    REQUIRE(graph.vertex_count() == 3);
    REQUIRE(*graph.get_edge_weight(1, 2) == Catch::Approx(1.0));
    REQUIRE(*graph.get_edge_weight(2, 0) == Catch::Approx(2.5));

    // `--` вплотную — неориентированное ребро, а не часть числа или имени.
    REQUIRE_THROWS_AS(load_dot_text("digraph { 0--1; }"), std::invalid_argument);
}

TEST_CASE("DOT rejects weight in default attributes", "[dot][io][validation]") {
    // Иначе `edge [weight=5]; a -> b;` молча подменил бы вес ребра.
    REQUIRE_THROWS_AS(load_dot_text("digraph { edge [weight=5]; a -> b; }"),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(load_dot_text("digraph { graph [weight=5]; a -> b; }"),
                      std::invalid_argument);

    // Обычные default-атрибуты без веса по-прежнему игнорируются.
    const Graph graph = load_dot_text("digraph { node [shape=box]; a -> b; }");
    REQUIRE(*graph.get_edge_weight(0, 1) == Catch::Approx(1.0));
}

TEST_CASE("DOT loader merges into an existing graph like JSON and CSV", "[dot][io]") {
    Graph graph;
    graph.add_vertex();
    graph.add_edge({0, 0, 7.0});

    const TempFile file{unique_temp_path("graphbase_dot_merge", ".dot")};
    {
        std::ofstream out(file.path);
        out << "digraph { 1 -> 2 [weight=1.5]; }";
    }
    graph.load_from_dot(file.path.string());

    REQUIRE(graph.vertex_count() == 3);
    REQUIRE(*graph.get_edge_weight(0, 0) == Catch::Approx(7.0));
    REQUIRE(*graph.get_edge_weight(1, 2) == Catch::Approx(1.5));
}

TEST_CASE("DOT name-based merge appends vertices instead of reusing them", "[dot][io]") {
    Graph graph;
    graph.add_vertex();
    graph.add_edge({0, 0, 7.0});

    const TempFile file{unique_temp_path("graphbase_dot_merge_names", ".dot")};
    {
        std::ofstream out(file.path);
        out << "digraph { a -> b [weight=2]; }";
    }
    graph.load_from_dot(file.path.string());

    // Имена — новые вершины после существующих: ребро не задевает вершину 0.
    REQUIRE(graph.vertex_count() == 3);
    REQUIRE(graph.has_edge(1, 2));
    REQUIRE(*graph.get_edge_weight(1, 2) == Catch::Approx(2.0));
    REQUIRE(*graph.get_edge_weight(0, 0) == Catch::Approx(7.0));
}
