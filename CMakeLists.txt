cmake_minimum_required(VERSION 3.20)
project(GraphBaseTool VERSION 2.1.0 LANGUAGES CXX)

include(GNUInstallDirs)

# PROJECT_IS_TOP_LEVEL появился только в CMake 3.21, а минимум здесь 3.20:
# на 3.20 он пуст и все ветки молча выключаются, поэтому сравниваем пути.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(GRAPHBASE_TESTS_DEFAULT ON)
    set(GRAPHBASE_BENCHMARKS_DEFAULT ON)
    set(GRAPHBASE_EXAMPLES_DEFAULT ON)
    set(GRAPHBASE_CLI_DEFAULT ON)
else()
    set(GRAPHBASE_TESTS_DEFAULT OFF)
    set(GRAPHBASE_BENCHMARKS_DEFAULT OFF)
    set(GRAPHBASE_EXAMPLES_DEFAULT OFF)
    set(GRAPHBASE_CLI_DEFAULT OFF)
endif()

option(GRAPHBASE_BUILD_TESTS "Build Catch2 unit tests" ${GRAPHBASE_TESTS_DEFAULT})
option(GRAPHBASE_BUILD_BENCHMARKS "Build benchmark executables" ${GRAPHBASE_BENCHMARKS_DEFAULT})
option(GRAPHBASE_BUILD_EXAMPLES "Build example programs" ${GRAPHBASE_EXAMPLES_DEFAULT})
option(GRAPHBASE_BUILD_CLI "Build the graphbase command-line tool" ${GRAPHBASE_CLI_DEFAULT})

# Имена примеров в одном месте: используются и target'ами, и регистрацией в ctest.
set(GRAPHBASE_EXAMPLES road_routing negative_weights grid_astar dijkstra_trace
    trace_algorithms)
option(GRAPHBASE_ENABLE_NATIVE "Enable -march=native (not portable)" OFF)
option(GRAPHBASE_USE_OPENMP "Use OpenMP for parallel Floyd-Warshall when available" ON)
option(GRAPHBASE_ENABLE_SANITIZERS "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

# Глобальные настройки не должны переопределять родительский проект при
# подключении через add_subdirectory/FetchContent.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    endif()
endif()

# --- Общие предупреждения ---
set(GRAPHBASE_WARNING_FLAGS)
if(MSVC)
    list(APPEND GRAPHBASE_WARNING_FLAGS /W4 /permissive- /utf-8)
else()
    list(APPEND GRAPHBASE_WARNING_FLAGS -Wall -Wextra -Wpedantic -Wshadow)
    # -march=native только по явному запросу: бинарь с ним непереносим.
    if(GRAPHBASE_ENABLE_NATIVE)
        list(APPEND GRAPHBASE_WARNING_FLAGS -march=native)
    endif()
endif()

# --- Санитайзеры ---
# Флаги применяются точечно к целям библиотеки, тестов, бенчмарков и примеров,
# а не через add_compile_options: иначе при add_subdirectory они протекли бы на
# цели родительского проекта. -fno-sanitize-recover превращает срабатывание
# UBSan в падение, иначе ctest его не заметит.
set(GRAPHBASE_SANITIZER_COMPILE_FLAGS)
set(GRAPHBASE_SANITIZER_LINK_FLAGS)
if(GRAPHBASE_ENABLE_SANITIZERS)
    include(CheckCXXCompilerFlag)
    # check_cxx_compiler_flag зовёт линковку без нашего флага: без рантайма
    # санитайзеров тест падает на __asan_init. Поэтому флаг дублируется
    # и на этапе линковки проверки.
    set(CMAKE_REQUIRED_LINK_OPTIONS "-fsanitize=address,undefined")
    check_cxx_compiler_flag("-fsanitize=address,undefined" GRAPHBASE_HAS_SANITIZERS)
    unset(CMAKE_REQUIRED_LINK_OPTIONS)
    if(NOT GRAPHBASE_HAS_SANITIZERS)
        message(WARNING
            "GRAPHBASE_ENABLE_SANITIZERS: toolchain does not support "
            "-fsanitize=address,undefined; ignoring")
    else()
        # -fno-omit-frame-pointer и -fno-sanitize-recover нужны только компилятору:
        # на линковке достаточно подключить рантайм санитайзеров.
        set(GRAPHBASE_SANITIZER_COMPILE_FLAGS
            -fsanitize=address,undefined
            -fno-omit-frame-pointer
            -fno-sanitize-recover=undefined)
        set(GRAPHBASE_SANITIZER_LINK_FLAGS -fsanitize=address,undefined)
        message(STATUS "Sanitizers enabled: AddressSanitizer + UndefinedBehaviorSanitizer")
    endif()
endif()

function(graphbase_enable_sanitizers target)
    if(GRAPHBASE_SANITIZER_COMPILE_FLAGS)
        target_compile_options(${target} PRIVATE ${GRAPHBASE_SANITIZER_COMPILE_FLAGS})
        target_link_options(${target} PRIVATE ${GRAPHBASE_SANITIZER_LINK_FLAGS})
    endif()
endfunction()

# --- Зависимости ---
include(FetchContent)

# nlohmann_json: системный пакет -> заголовок в include -> загрузка.
# Если родительский проект уже объявил цель (add_subdirectory), не дублируем её.
if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json CONFIG QUIET)
    if(NOT nlohmann_json_FOUND)
        find_path(NLOHMANN_JSON_INCLUDE_DIR nlohmann/json.hpp)
        if(NLOHMANN_JSON_INCLUDE_DIR)
            add_library(nlohmann_json INTERFACE)
            target_include_directories(nlohmann_json INTERFACE "${NLOHMANN_JSON_INCLUDE_DIR}")
            add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json)
        else()
            message(STATUS "nlohmann_json not found locally: fetching v3.11.3")
            FetchContent_Declare(nlohmann_json
                URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
                DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
            FetchContent_MakeAvailable(nlohmann_json)
        endif()
    endif()
endif()

# --- Библиотека ---
add_library(GraphBaseTool STATIC src/graph.cpp)
add_library(GraphBaseTool::GraphBaseTool ALIAS GraphBaseTool)
target_compile_features(GraphBaseTool PUBLIC cxx_std_20)
target_include_directories(GraphBaseTool
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        $<TARGET_PROPERTY:nlohmann_json::nlohmann_json,INTERFACE_INCLUDE_DIRECTORIES>
)
target_compile_options(GraphBaseTool PRIVATE ${GRAPHBASE_WARNING_FLAGS})
graphbase_enable_sanitizers(GraphBaseTool)
# Объекты статической библиотеки инструментированы, поэтому потребителю нужен
# рантайм санитайзеров. LINK_OPTIONS на STATIC-цели не применяются, а без
# проброса линковка падает на __asan_init/__ubsan_handle_*. BUILD_INTERFACE
# оставляет флаг в build tree и не пускает его в установленный экспорт.
foreach(flag IN LISTS GRAPHBASE_SANITIZER_LINK_FLAGS)
    target_link_options(GraphBaseTool INTERFACE "$<BUILD_INTERFACE:${flag}>")
endforeach()
set_target_properties(GraphBaseTool PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    POSITION_INDEPENDENT_CODE ON
)

if(GRAPHBASE_USE_OPENMP)
    find_package(OpenMP QUIET)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(GraphBaseTool PUBLIC OpenMP::OpenMP_CXX)
        message(STATUS "OpenMP found: parallel Floyd-Warshall uses OpenMP")
    else()
        message(STATUS "OpenMP not found: parallel Floyd-Warshall uses std::thread")
    endif()
endif()

# Fallback без OpenMP использует std::thread: на старых glibc и на BSD/macOS
# без явной линковки Threads::Threads будет ошибка линковки.
find_package(Threads REQUIRED)
target_link_libraries(GraphBaseTool PRIVATE Threads::Threads)

# GetProcessMemoryInfo живёт в psapi: зависимость самой библиотеки, не бенчмарков.
if(WIN32)
    target_link_libraries(GraphBaseTool PRIVATE psapi)
endif()

# --- CLI ---
# Логика вынесена в статическую библиотеку: тесты зовут run() напрямую, без
# запуска процессов и поиска бинаря в build tree.
if(GRAPHBASE_BUILD_CLI)
    add_library(graphbase_cli STATIC cli/graphbase_cli.cpp)
    target_include_directories(graphbase_cli PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/cli>)
    target_link_libraries(graphbase_cli PUBLIC GraphBaseTool PRIVATE nlohmann_json::nlohmann_json)
    target_compile_options(graphbase_cli PRIVATE ${GRAPHBASE_WARNING_FLAGS})
    target_compile_definitions(graphbase_cli PRIVATE GRAPHBASE_CLI_VERSION="${PROJECT_VERSION}")
    graphbase_enable_sanitizers(graphbase_cli)

    add_executable(graphbase cli/main.cpp)
    target_link_libraries(graphbase PRIVATE graphbase_cli)
    target_compile_options(graphbase PRIVATE ${GRAPHBASE_WARNING_FLAGS})
    graphbase_enable_sanitizers(graphbase)
endif()

# --- Тесты ---
if(GRAPHBASE_BUILD_TESTS)
    find_package(Catch2 3 CONFIG QUIET)
    if(NOT Catch2_FOUND)
        message(STATUS "Catch2 3 not found locally: fetching v3.7.1")
        set(CATCH_BUILD_TESTING OFF CACHE BOOL "" FORCE)
        set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
        set(CATCH_INSTALL_EXTRAS OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(Catch2
            GIT_REPOSITORY https://github.com/catchorg/Catch2.git
            GIT_TAG v3.7.1
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(Catch2)
    endif()

    add_executable(graphbase_graph_test tests/graph_test.cpp tests/dot_test.cpp)
    set_target_properties(graphbase_graph_test PROPERTIES OUTPUT_NAME graph_test)
    target_link_libraries(graphbase_graph_test PRIVATE GraphBaseTool Catch2::Catch2WithMain)
    target_compile_options(graphbase_graph_test PRIVATE ${GRAPHBASE_WARNING_FLAGS})
    graphbase_enable_sanitizers(graphbase_graph_test)

    if(TARGET graphbase_cli)
        add_executable(graphbase_cli_test tests/cli_test.cpp)
        set_target_properties(graphbase_cli_test PROPERTIES OUTPUT_NAME cli_test)
        target_link_libraries(graphbase_cli_test PRIVATE graphbase_cli
            nlohmann_json::nlohmann_json Catch2::Catch2WithMain)
        target_compile_options(graphbase_cli_test PRIVATE ${GRAPHBASE_WARNING_FLAGS})
        graphbase_enable_sanitizers(graphbase_cli_test)
    endif()
endif()

# --- Бенчмарки ---
if(GRAPHBASE_BUILD_BENCHMARKS)
    add_executable(graphbase_performance_test benchmarks/performance_test.cpp)
    set_target_properties(graphbase_performance_test PROPERTIES OUTPUT_NAME performance_test)
    target_link_libraries(graphbase_performance_test PRIVATE
        GraphBaseTool nlohmann_json::nlohmann_json)
    target_compile_options(graphbase_performance_test PRIVATE ${GRAPHBASE_WARNING_FLAGS})
    graphbase_enable_sanitizers(graphbase_performance_test)
    if(WIN32)
        target_link_libraries(graphbase_performance_test PRIVATE psapi)
    endif()

    find_path(BOOST_GRAPH_INCLUDE_DIR boost/graph/adjacency_list.hpp)
    if(BOOST_GRAPH_INCLUDE_DIR)
        add_executable(graphbase_boost_benchmark benchmarks/boost_benchmark.cpp)
        set_target_properties(graphbase_boost_benchmark PROPERTIES OUTPUT_NAME boost_benchmark)
        target_link_libraries(graphbase_boost_benchmark PRIVATE GraphBaseTool Threads::Threads)
        target_compile_options(graphbase_boost_benchmark PRIVATE ${GRAPHBASE_WARNING_FLAGS})
        graphbase_enable_sanitizers(graphbase_boost_benchmark)
        target_include_directories(graphbase_boost_benchmark SYSTEM PRIVATE "${BOOST_GRAPH_INCLUDE_DIR}")
        if(WIN32)
            target_link_libraries(graphbase_boost_benchmark PRIVATE psapi)
        endif()

        # Честное сравнение: общий датасет с performance_test (2×N рёбер),
        # а не историческая плотность boost_benchmark.
        add_executable(graphbase_compare_boost benchmarks/compare_boost.cpp)
        set_target_properties(graphbase_compare_boost PROPERTIES OUTPUT_NAME compare_boost)
        target_link_libraries(graphbase_compare_boost PRIVATE GraphBaseTool Threads::Threads)
        target_compile_options(graphbase_compare_boost PRIVATE ${GRAPHBASE_WARNING_FLAGS})
        graphbase_enable_sanitizers(graphbase_compare_boost)
        target_include_directories(graphbase_compare_boost SYSTEM PRIVATE "${BOOST_GRAPH_INCLUDE_DIR}")
        if(WIN32)
            target_link_libraries(graphbase_compare_boost PRIVATE psapi)
        endif()
    else()
        message(STATUS "Boost Graph headers not found: boost_benchmark/compare_boost targets skipped.")
    endif()
endif()

# --- Примеры ---
if(GRAPHBASE_BUILD_EXAMPLES)
    foreach(example IN LISTS GRAPHBASE_EXAMPLES)
        add_executable(graphbase_example_${example} examples/${example}.cpp)
        set_target_properties(graphbase_example_${example} PROPERTIES OUTPUT_NAME ${example})
        target_link_libraries(graphbase_example_${example} PRIVATE GraphBaseTool)
        target_compile_options(graphbase_example_${example} PRIVATE ${GRAPHBASE_WARNING_FLAGS})
        graphbase_enable_sanitizers(graphbase_example_${example})
    endforeach()
endif()

# --- CTest (регистрируем только когда проект собирается сам по себе) ---
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
    if(TARGET graphbase_graph_test)
        add_test(NAME graph_test COMMAND graphbase_graph_test)
    endif()
    if(TARGET graphbase_cli_test)
        add_test(NAME cli_test COMMAND graphbase_cli_test)
    endif()
    # Единственная проверка, что CLI годится для subprocess-интеграции: обёртка
    # integrations/python зовёт тот же бинарь, что и пользователь. Тест требует
    # Python и запуска собранного бинаря, поэтому при кросс-сборке не ставится.
    if(GRAPHBASE_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING AND TARGET graphbase
            AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/integrations/python")
        # Без Python тест не регистрируется — сборка от этого не зависит.
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_test(NAME python_cli_test
                COMMAND ${CMAKE_COMMAND} -E env GRAPHBASE_BIN=$<TARGET_FILE:graphbase>
                    ${Python3_EXECUTABLE} -m unittest discover
                    -s ${CMAKE_CURRENT_SOURCE_DIR}/integrations/python
                    -p test_*.py -v)
            set_tests_properties(python_cli_test PROPERTIES
                LABELS "integration" TIMEOUT 120)
        endif()
    endif()
    if(TARGET graphbase_performance_test)
        add_test(NAME performance_test COMMAND graphbase_performance_test)
        set_tests_properties(performance_test PROPERTIES LABELS "benchmark" TIMEOUT 300)
    endif()
    foreach(example IN LISTS GRAPHBASE_EXAMPLES)
        if(TARGET graphbase_example_${example})
            # Полагаемся на код возврата: пример сам проверяет ожидания и
            # возвращает 1 при расхождении.
            add_test(NAME example_${example} COMMAND graphbase_example_${example})
            set_tests_properties(example_${example} PROPERTIES
                LABELS "example"
                TIMEOUT 60)
        endif()
    endforeach()
    # Пример интеграции — отдельный проект-потребитель: собирается через
    # find_package по build-tree экспорту, как собирал бы пользователь, и сам
    # проверяет A* против Dijkstra и инвалидацию кэша.
    if(GRAPHBASE_BUILD_EXAMPLES AND NOT CMAKE_CROSSCOMPILING
            AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/integrations/cpp/CMakeLists.txt")
        # Флаги санитайзеров у библиотеки приватные: во вложенной сборке их надо
        # передать явно, иначе код примера останется вне ASan/UBSan.
        set(integration_cxx_flags "")
        if(GRAPHBASE_SANITIZER_COMPILE_FLAGS)
            string(JOIN " " integration_cxx_flags ${GRAPHBASE_SANITIZER_COMPILE_FLAGS})
        endif()
        add_test(NAME cpp_integration_test
            COMMAND ${CMAKE_COMMAND}
                "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/integrations/cpp"
                "-DBINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}/cpp-integration"
                "-DPREFIX_PATH=${CMAKE_CURRENT_BINARY_DIR}"
                "-DDATA_DIR=${CMAKE_CURRENT_SOURCE_DIR}/integrations/cpp/data"
                "-DSANITIZER_CXX_FLAGS=${integration_cxx_flags}"
                "-DGENERATOR=${CMAKE_GENERATOR}"
                "-DGENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
                "-DGENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
                "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/integrations/cpp/run_test.cmake")
        set_tests_properties(cpp_integration_test PROPERTIES
            LABELS "integration" TIMEOUT 300)
    endif()
endif()

# --- Установка (только когда проект собирается сам по себе) ---
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
install(TARGETS GraphBaseTool EXPORT GraphBaseToolTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
if(TARGET graphbase)
    install(TARGETS graphbase RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(EXPORT GraphBaseToolTargets
    FILE GraphBaseToolTargets.cmake
    NAMESPACE GraphBaseTool::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/GraphBaseTool
)

# Экспорт build tree: find_package(GraphBaseTool) работает без install, поэтому
# интеграционный пример и локальные потребители видят ту же цель, что и после
# установки. Артефакты лежат в build/ и в репозиторий не попадают.
export(EXPORT GraphBaseToolTargets
    FILE "${CMAKE_CURRENT_BINARY_DIR}/GraphBaseToolTargets.cmake"
    NAMESPACE GraphBaseTool::
)

include(CMakePackageConfigHelpers)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/GraphBaseToolConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/GraphBaseToolConfig.cmake"
    "include(CMakeFindDependencyMacro)\n"
    "find_dependency(Threads)\n"
)
if(GRAPHBASE_USE_OPENMP AND OpenMP_CXX_FOUND)
    file(APPEND "${CMAKE_CURRENT_BINARY_DIR}/GraphBaseToolConfig.cmake"
        "find_dependency(OpenMP)\n"
    )
endif()
file(APPEND "${CMAKE_CURRENT_BINARY_DIR}/GraphBaseToolConfig.cmake"
    "include(\"\${CMAKE_CURRENT_LIST_DIR}/GraphBaseToolTargets.cmake\")\n"
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/GraphBaseToolConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/GraphBaseToolConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/GraphBaseTool
)
endif()
