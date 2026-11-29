// MiniDB — исполнитель DDL
//
//  Применяет разобранные инструкции CREATE TABLE / DROP TABLE / DESCRIBE
//  к каталогу: преобразует ColumnDef в Column, вычисляет DEFAULT,
//  проверяет схему и возвращает краткий итог для REPL.

#pragma once

#include "minidb/catalog/catalog.hpp"
#include "minidb/common/result.hpp"
#include "minidb/sql/ast.hpp"

#include <string>

namespace minidb::exec {

/// Результат выполнения DDL-инструкции.
struct DdlResult {
    std::string summary;  ///< строка для "OK ..."
    std::string output;   ///< дополнительный вывод (схема для DESCRIBE)
};

/// Выполнить DDL-инструкцию над каталогом.
[[nodiscard]] Result<DdlResult> execute_ddl(Catalog& catalog,
                                            const sql::Statement& statement);

}  // namespace minidb::exec
