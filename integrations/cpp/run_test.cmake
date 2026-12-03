# Драйвер ctest для integrations/cpp: пример собирается как внешний
# потребитель — отдельным проектом через find_package(GraphBaseTool), а не
# через add_subdirectory. Так проверяется то, что реально получает пользователь.
#
# Обязательные переменные (передаются из CTest через -D):
#   SOURCE_DIR  — каталог примера
#   BINARY_DIR  — куда собирать
#   PREFIX_PATH — каталог с GraphBaseToolConfig.cmake (build tree или install)
#   DATA_DIR    — каталог с city.dot и city_coords.csv
# Необязательные:
#   GENERATOR, GENERATOR_PLATFORM, GENERATOR_TOOLSET, CXX_COMPILER — тулчейн
#   родительской сборки; SANITIZER_CXX_FLAGS — флаги инструментирования.

foreach(required SOURCE_DIR BINARY_DIR PREFIX_PATH DATA_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "run_test.cmake: ${required} is not set")
    endif()
endforeach()

set(app_build "${BINARY_DIR}/build")

# Без явного генератора и компилятора вложенный cmake возьмёт значения по
# умолчанию: clang-библиотеку можно попытаться слинковать g++-объектами.
set(generator_args)
if(DEFINED GENERATOR AND NOT GENERATOR STREQUAL "")
    list(APPEND generator_args -G "${GENERATOR}")
    if(DEFINED GENERATOR_PLATFORM AND NOT GENERATOR_PLATFORM STREQUAL "")
        list(APPEND generator_args -A "${GENERATOR_PLATFORM}")
    endif()
    if(DEFINED GENERATOR_TOOLSET AND NOT GENERATOR_TOOLSET STREQUAL "")
        list(APPEND generator_args -T "${GENERATOR_TOOLSET}")
    endif()
endif()

set(configure_flags)
if(DEFINED CXX_COMPILER AND NOT CXX_COMPILER STREQUAL "")
    list(APPEND configure_flags "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
# Санитайзеры библиотеки приватные: без этого код примера не инструментирован.
if(DEFINED SANITIZER_CXX_FLAGS AND NOT SANITIZER_CXX_FLAGS STREQUAL "")
    list(APPEND configure_flags "-DCMAKE_CXX_FLAGS=${SANITIZER_CXX_FLAGS}")
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" ${generator_args}
        -S "${SOURCE_DIR}"
        -B "${app_build}"
        "-DCMAKE_PREFIX_PATH=${PREFIX_PATH}"
        -DCMAKE_BUILD_TYPE=Release
        "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=${app_build}/bin"
        ${configure_flags}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE configure_output
    ERROR_VARIABLE configure_error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "configure failed (${result}):\n${configure_output}\n${configure_error}")
endif()

# --config Release нужен multi-config генераторам (MSVC), остальным не мешает.
execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${app_build}" --config Release --parallel
    RESULT_VARIABLE result
    OUTPUT_VARIABLE build_output
    ERROR_VARIABLE build_error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "build failed (${result}):\n${build_output}\n${build_error}")
endif()

# Путь к бинарю зависит от генератора (bin/, bin/Release/, .exe).
set(app_binaries)
if(CMAKE_HOST_WIN32)
    file(GLOB_RECURSE app_binaries "${app_build}/delivery_router.exe")
else()
    file(GLOB_RECURSE app_binaries "${app_build}/delivery_router")
endif()
list(LENGTH app_binaries app_binaries_count)
if(NOT app_binaries_count EQUAL 1)
    message(FATAL_ERROR
        "expected exactly one delivery_router binary, found ${app_binaries_count}: ${app_binaries}")
endif()
list(GET app_binaries 0 app_binary)

# Обычный режим: приложение само проверяет инварианты и возвращает код.
execute_process(
    COMMAND "${app_binary}" "${DATA_DIR}/city.dot" "${DATA_DIR}/city_coords.csv" 0 4 7 11
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "delivery_router self-check failed with code ${result}")
endif()

# --json: отчёт разбирается штатным string(JSON), а не поиском подстроки,
# чтобы форматирование вывода не было частью контракта.
execute_process(
    COMMAND "${app_binary}" --json "${DATA_DIR}/city.dot" "${DATA_DIR}/city_coords.csv" 0 4 7 11
    RESULT_VARIABLE result
    OUTPUT_VARIABLE json_output
    ERROR_VARIABLE json_error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "delivery_router --json failed (${result}):\n${json_error}")
endif()

string(JSON schema_version ERROR_VARIABLE parse_error GET "${json_output}" schema_version)
if(parse_error)
    message(FATAL_ERROR "cannot parse the JSON report (${parse_error}):\n${json_output}")
endif()
if(NOT schema_version EQUAL 1)
    message(FATAL_ERROR "unexpected schema_version in the JSON report: ${schema_version}")
endif()

string(JSON checks_passed ERROR_VARIABLE parse_error GET "${json_output}" checks passed)
if(parse_error)
    message(FATAL_ERROR "cannot parse the JSON report (${parse_error}):\n${json_output}")
endif()
if(NOT checks_passed)
    message(FATAL_ERROR "example self-check failed:\n${json_output}")
endif()

# Инвалидация кэша должна реально проверяться на приложенных данных, иначе
# тест перестанет ловить регрессию библиотеки.
string(JSON cache_checked ERROR_VARIABLE parse_error GET "${json_output}" checks cache_checked)
if(parse_error)
    message(FATAL_ERROR "cannot parse the JSON report (${parse_error}):\n${json_output}")
endif()
if(NOT cache_checked)
    message(FATAL_ERROR "cache invalidation was not exercised by the example data:\n${json_output}")
endif()
