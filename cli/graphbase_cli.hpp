#pragma once

#include <iosfwd>

// CLI над библиотекой: граф из JSON/DOT, результат алгоритма в JSON.
// Отдельная цель нужна, чтобы тесты звали run() напрямую, без процессов.
namespace routing::cli {

// Коды возврата: успех, ошибка аргументов, ошибка входных данных, ошибка I/O.
inline constexpr int kExitOk = 0;
inline constexpr int kExitUsage = 1;
inline constexpr int kExitInvalidInput = 2;
inline constexpr int kExitIoError = 3;

// argv[0] — имя программы. Результат пишется в out, диагностика — в err.
int run(int argc, const char* const* argv, std::ostream& out, std::ostream& err);

}  // namespace routing::cli
