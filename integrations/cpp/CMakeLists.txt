cmake_minimum_required(VERSION 3.20)
project(graphbase_delivery LANGUAGES CXX)

# Отдельный проект-потребитель: собирается через find_package по установленному
# пакету или по экспорту build tree, без add_subdirectory. Именно так библиотеку
# подключает чужое приложение, поэтому этот каталог и есть «реальный кейс».
#
#   cmake -S integrations/cpp -B build-cpp -DCMAKE_PREFIX_PATH=/path/to/graphbase
#   cmake --build build-cpp -j"$(nproc)"
#   ./build-cpp/delivery_router data/city.dot data/city_coords.csv 0 4 7 11

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(GraphBaseTool CONFIG REQUIRED)

add_executable(delivery_router
    src/main.cpp
    src/dispatch.cpp
)
target_link_libraries(delivery_router PRIVATE GraphBaseTool::GraphBaseTool)

if(MSVC)
    target_compile_options(delivery_router PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(delivery_router PRIVATE -Wall -Wextra -Wpedantic -Wshadow)
endif()
