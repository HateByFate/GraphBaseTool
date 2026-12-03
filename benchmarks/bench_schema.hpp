#pragma once

// Общие поля строки benchmark-JSON.
//
// Источник правды по формату — benchmarks/schema/benchmark_row.schema.json;
// версия и единица времени должны совпадать с const в схеме. Расхождение
// ловит benchmarks/validate_benchmarks.py (гоняется в CI на выводе
// performance_test), поэтому править надо оба места сразу.
namespace graphbase_bench {

inline constexpr int kSchemaVersion = 1;

// Имя ключа уже говорит про миллисекунды; поле unit дублирует это явно,
// чтобы прочитать единицу можно было без знания соглашений.
inline constexpr const char* kTimeUnit = "ms";

}  // namespace graphbase_bench
