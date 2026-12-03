#include "graphbase_cli.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct CliResult {
    int code = 0;
    std::string out;
    std::string err;
};

// argv[0] — имя программы, как при реальном запуске.
CliResult run_cli(const std::vector<std::string>& args) {
    std::vector<const char*> argv;
    argv.reserve(args.size() + 1);
    argv.push_back("graphbase");
    for (const auto& arg : args) {
        argv.push_back(arg.c_str());
    }

    std::ostringstream out;
    std::ostringstream err;
    const int code = routing::cli::run(static_cast<int>(argv.size()), argv.data(), out, err);
    return CliResult{code, out.str(), err.str()};
}

std::filesystem::path unique_temp_path(const std::string& stem, const std::string& ext) {
    static std::atomic<std::size_t> counter{0};
    return std::filesystem::temp_directory_path() /
           (stem + "_" + std::to_string(counter.fetch_add(1)) + ext);
}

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

void write_text(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

constexpr const char* kTriangleJson =
    R"({"edges":[{"from":0,"to":1,"weight":2.5},)"
    R"({"from":1,"to":2,"weight":1.5},)"
    R"({"from":0,"to":2,"weight":10.0}]})";

}  // namespace

TEST_CASE("CLI dijkstra prints distances and path", "[cli][dijkstra]") {
    const TempFile graph_file{unique_temp_path("graphbase_cli", ".json")};
    write_text(graph_file.path, kTriangleJson);

    const CliResult result = run_cli(
        {"dijkstra", "--graph", graph_file.path.string(), "--from", "0", "--to", "2"});

    REQUIRE(result.code == routing::cli::kExitOk);
    const auto document = nlohmann::json::parse(result.out);
    REQUIRE(document["schema_version"] == 1);
    REQUIRE(document["algorithm"] == "dijkstra");
    REQUIRE(document["graph"]["vertices"] == 3);
    REQUIRE(document["graph"]["edges"] == 3);
    REQUIRE(document["source"] == 0);
    REQUIRE(document["target"] == 2);
    REQUIRE(document["distances"].size() == 3);
    REQUIRE(document["distances"][0].get<double>() == Catch::Approx(0.0));
    REQUIRE(document["distances"][1].get<double>() == Catch::Approx(2.5));
    REQUIRE(document["distances"][2].get<double>() == Catch::Approx(4.0));
    REQUIRE(document["path"] == nlohmann::json::array({0, 1, 2}));
    REQUIRE(document["path_weight"].get<double>() == Catch::Approx(4.0));
}

TEST_CASE("CLI dijkstra marks unreachable target as null", "[cli][dijkstra]") {
    const TempFile graph_file{unique_temp_path("graphbase_cli", ".json")};
    // Вершина 3 появляется только как хвост петли, поэтому из 2 она недостижима.
    write_text(graph_file.path, R"({"edges":[{"from":0,"to":1,"weight":1.0},)"
                                R"({"from":1,"to":2,"weight":1.0},)"
                                R"({"from":3,"to":3,"weight":1.0}]})");

    const CliResult result = run_cli(
        {"dijkstra", "--graph", graph_file.path.string(), "--from", "0", "--to", "3"});

    REQUIRE(result.code == routing::cli::kExitOk);
    const auto document = nlohmann::json::parse(result.out);
    REQUIRE(document["distances"][3].is_null());
    REQUIRE(document["path"].is_null());
    REQUIRE(document["path_weight"].is_null());
}

TEST_CASE("CLI dijkstra without --to omits path", "[cli][dijkstra]") {
    const TempFile graph_file{unique_temp_path("graphbase_cli", ".json")};
    write_text(graph_file.path, kTriangleJson);

    const CliResult result = run_cli({"dijkstra", "--graph", graph_file.path.string(), "--from", "0"});

    REQUIRE(result.code == routing::cli::kExitOk);
    const auto document = nlohmann::json::parse(result.out);
    REQUIRE(document["distances"].size() == 3);
    REQUIRE_FALSE(document.contains("path"));
    REQUIRE_FALSE(document.contains("target"));
}

TEST_CASE("CLI bellman-ford reports reachable negative cycle", "[cli][bellman-ford]") {
    const TempFile cycle_file{unique_temp_path("graphbase_cli_cycle", ".json")};
    write_text(cycle_file.path, R"({"edges":[{"from":0,"to":1,"weight":1.0},)"
                                 R"({"from":1,"to":2,"weight":-2.0},)"
                                 R"({"from":2,"to":1,"weight":-2.0}]})");

    const CliResult cyclic =
        run_cli({"bellman-ford", "--graph", cycle_file.path.string(), "--from", "0"});
    REQUIRE(cyclic.code == routing::cli::kExitOk);
    const auto cyclic_json = nlohmann::json::parse(cyclic.out);
    REQUIRE(cyclic_json["has_negative_cycle"] == true);
    REQUIRE(cyclic_json["distances"].size() == 3);

    const TempFile acyclic_file{unique_temp_path("graphbase_cli_negative", ".json")};
    write_text(acyclic_file.path, R"({"edges":[{"from":0,"to":1,"weight":-1.5}]})");

    const CliResult acyclic =
        run_cli({"bellman-ford", "--graph", acyclic_file.path.string(), "--from", "0"});
    REQUIRE(acyclic.code == routing::cli::kExitOk);
    const auto acyclic_json = nlohmann::json::parse(acyclic.out);
    REQUIRE(acyclic_json["has_negative_cycle"] == false);
    REQUIRE(acyclic_json["distances"][1].get<double>() == Catch::Approx(-1.5));
}

TEST_CASE("CLI floyd-warshall prints matrix and single row", "[cli][floyd]") {
    const TempFile graph_file{unique_temp_path("graphbase_cli", ".json")};
    write_text(graph_file.path, R"({"edges":[{"from":0,"to":1,"weight":3.0}]})");

    const CliResult matrix_result =
        run_cli({"floyd-warshall", "--graph", graph_file.path.string()});
    REQUIRE(matrix_result.code == routing::cli::kExitOk);
    const auto matrix = nlohmann::json::parse(matrix_result.out)["distances"];
    REQUIRE(matrix.size() == 2);
    REQUIRE(matrix[0][0].get<double>() == Catch::Approx(0.0));
    REQUIRE(matrix[0][1].get<double>() == Catch::Approx(3.0));
    REQUIRE(matrix[1][0].is_null());
    REQUIRE(matrix[1][1].get<double>() == Catch::Approx(0.0));

    const CliResult row_result =
        run_cli({"floyd-warshall", "--graph", graph_file.path.string(), "--from", "1"});
    REQUIRE(row_result.code == routing::cli::kExitOk);
    const auto row_document = nlohmann::json::parse(row_result.out);
    REQUIRE(row_document["source"] == 1);
    REQUIRE(row_document["distances"].size() == 2);
    REQUIRE(row_document["distances"][0].is_null());
    REQUIRE(row_document["distances"][1].get<double>() == Catch::Approx(0.0));
}

TEST_CASE("CLI info reports sizes and statistics", "[cli][info]") {
    const TempFile graph_file{unique_temp_path("graphbase_cli", ".json")};
    write_text(graph_file.path, kTriangleJson);

    const CliResult result = run_cli({"info", "--graph", graph_file.path.string()});

    REQUIRE(result.code == routing::cli::kExitOk);
    const auto document = nlohmann::json::parse(result.out);
    REQUIRE(document["algorithm"] == "info");
    REQUIRE(document["graph"]["vertices"] == 3);
    REQUIRE(document["graph"]["edges"] == 3);
    REQUIRE(document["has_negative_cycle"] == false);
    REQUIRE(document["stats"].contains("max_degree"));
    REQUIRE(document["stats"].contains("connected_components"));
}

TEST_CASE("CLI reads DOT graphs", "[cli][dot]") {
    const TempFile graph_file{unique_temp_path("graphbase_cli", ".dot")};
    write_text(graph_file.path, "digraph { a -> b [weight=2]; b -> c [weight=0.5]; }");

    const CliResult result =
        run_cli({"dijkstra", "--graph", graph_file.path.string(), "--from", "0", "--to", "2"});

    REQUIRE(result.code == routing::cli::kExitOk);
    const auto document = nlohmann::json::parse(result.out);
    REQUIRE(document["graph"]["vertices"] == 3);
    REQUIRE(document["path"] == nlohmann::json::array({0, 1, 2}));
    REQUIRE(document["path_weight"].get<double>() == Catch::Approx(2.5));
}

TEST_CASE("CLI writes JSON to a file", "[cli][output]") {
    const TempFile graph_file{unique_temp_path("graphbase_cli", ".json")};
    const TempFile out_file{unique_temp_path("graphbase_cli_out", ".json")};
    write_text(graph_file.path, kTriangleJson);

    const CliResult result = run_cli({"dijkstra", "--graph", graph_file.path.string(), "--from",
                                      "0", "-o", out_file.path.string()});

    REQUIRE(result.code == routing::cli::kExitOk);
    REQUIRE(result.out.empty());

    std::ifstream in(out_file.path);
    std::stringstream buffer;
    buffer << in.rdbuf();
    const auto document = nlohmann::json::parse(buffer.str());
    REQUIRE(document["distances"].size() == 3);
}

TEST_CASE("CLI rejects bad usage", "[cli][validation]") {
    const TempFile graph_file{unique_temp_path("graphbase_cli", ".json")};
    write_text(graph_file.path, kTriangleJson);
    const std::string graph = graph_file.path.string();

    // Без команды и с неизвестной командой — ошибка аргументов.
    REQUIRE(run_cli({}).code == routing::cli::kExitUsage);
    REQUIRE(run_cli({"frobnicate", "--graph", graph}).code == routing::cli::kExitUsage);
    REQUIRE(run_cli({"dijkstra"}).code == routing::cli::kExitUsage);
    REQUIRE(run_cli({"dijkstra", "--graph"}).code == routing::cli::kExitUsage);
    REQUIRE(run_cli({"dijkstra", "--graph", graph}).code == routing::cli::kExitUsage);
    REQUIRE(run_cli({"dijkstra", "--graph", graph, "--from", "abc"}).code ==
            routing::cli::kExitUsage);
    REQUIRE(run_cli({"dijkstra", "--graph", graph, "--bogus"}).code ==
            routing::cli::kExitUsage);
    // bellman-ford и floyd-warshall не отдают путь.
    REQUIRE(run_cli({"bellman-ford", "--graph", graph, "--from", "0", "--to", "1"}).code ==
            routing::cli::kExitUsage);
    REQUIRE(run_cli({"floyd-warshall", "--graph", graph, "--to", "1"}).code ==
            routing::cli::kExitUsage);
    // Неизвестная команда — ошибка аргументов, даже если файла нет: код не
    // должен зависеть от I/O.
    REQUIRE(run_cli({"dijkstraa", "--graph", "/nonexistent/graph.json"}).code ==
            routing::cli::kExitUsage);
    // Неизвестное расширение графа.
    REQUIRE(run_cli({"dijkstra", "--graph", "graph.txt", "--from", "0"}).code ==
            routing::cli::kExitUsage);
}

TEST_CASE("CLI separates input errors from I/O errors", "[cli][validation]") {
    const TempFile broken_json{unique_temp_path("graphbase_cli_broken", ".json")};
    write_text(broken_json.path, R"({"edges":[{"from":0,)");

    const TempFile negative_json{unique_temp_path("graphbase_cli_negative", ".json")};
    write_text(negative_json.path, R"({"edges":[{"from":0,"to":1,"weight":-1.0}]})");

    const TempFile graph_file{unique_temp_path("graphbase_cli", ".json")};
    write_text(graph_file.path, kTriangleJson);

    // Битый JSON и отрицательный вес у Дейкстры — входные данные (2).
    REQUIRE(run_cli({"dijkstra", "--graph", broken_json.path.string(), "--from", "0"}).code ==
            routing::cli::kExitInvalidInput);
    REQUIRE(run_cli({"dijkstra", "--graph", negative_json.path.string(), "--from", "0"}).code ==
            routing::cli::kExitInvalidInput);
    // Вершина вне графа — тоже входные данные.
    REQUIRE(
        run_cli({"dijkstra", "--graph", graph_file.path.string(), "--from", "99"}).code ==
        routing::cli::kExitInvalidInput);
    // Отсутствующий файл — I/O (3).
    REQUIRE(run_cli({"dijkstra", "--graph", "/nonexistent/graph.json", "--from", "0"}).code ==
            routing::cli::kExitIoError);
}

TEST_CASE("CLI help and version are exit-zero", "[cli][usage]") {
    const CliResult help = run_cli({"--help"});
    REQUIRE(help.code == routing::cli::kExitOk);
    REQUIRE(help.out.find("Использование") != std::string::npos);

    const CliResult version = run_cli({"--version"});
    REQUIRE(version.code == routing::cli::kExitOk);
    REQUIRE(version.out.find("graphbase") != std::string::npos);
}
