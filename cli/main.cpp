#include "graphbase_cli.hpp"

#include <iostream>

int main(int argc, char** argv) {
    return routing::cli::run(argc, argv, std::cout, std::cerr);
}
