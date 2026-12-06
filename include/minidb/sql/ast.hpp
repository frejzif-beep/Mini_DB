// MiniDB — абстрактное синтаксическое дерево (AST)
//
//  Узлы выражений (литерал, ссылка на колонку, унарная и бинарная операции,
//  IS NULL, вызов функции) и узлы инструкций (CREATE TABLE, INSERT, SELECT).
//  Дерево строится парсером и не знает ни о каталоге, ни о страницах.

#pragma once

#include "minidb/common/type_id.hpp"
#include "minidb/common/value.hpp"
#include "minidb/sql/token.hpp"

#include <memory>
#include <string>
#include <vector>

namespace minidb::sql {

/// Вид узла выражения.
enum class ExprKind : std::uint8_t {
    Literal,
    ColumnRef,
    Unary,
    Binary,
    IsNull,
    In,
    Between,
    FunctionCall,
};

/// Базовый узел выражения.
struct Expr {
    /// Виртуальный деструктор для полиморфного удаления.
    virtual ~Expr() = default;

    /// Вид узла (без dynamic_cast в горячем пути).
    [[nodiscard]] virtual ExprKind kind() const noexcept = 0;

    Position pos;  ///< позиция начала выражения в запросе
};

/// Умный указатель на выражение.
using ExprPtr = std::unique_ptr<Expr>;

/// Литерал: число, строка, TRUE/FALSE или NULL.
struct LiteralExpr final : Expr {
    /// Создать литерал со значением и позицией.
    LiteralExpr(Value literal, Position position) : value(std::move(literal)) { pos = position; }

    /// Вид узла.
    [[nodiscard]] ExprKind kind() const noexcept override { return ExprKind::Literal; }

    Value value;
};

/// Ссылка на колонку: `name` или `table.name`.
struct ColumnRefExpr final : Expr {
    /// Создать ссылку на колонку.
    ColumnRefExpr(std::string table_name, std::string column_name, Position position)
        : table(std::move(table_name)), name(std::move(column_name)) {
        pos = position;
    }

    /// Вид узла.
    [[nodiscard]] ExprKind kind() const noexcept override { return ExprKind::ColumnRef; }

    std::string table;  ///< пусто, если имя не квалифицировано
    std::string name;
};

/// Унарная операция: унарный плюс, минус или NOT.
struct UnaryExpr final : Expr {
    /// Виды унарных операций.
    enum class Op : std::uint8_t { Plus, Minus, Not };

    /// Создать унарную операцию.
    UnaryExpr(Op operation, ExprPtr operand_expr, Position position)
        : op(operation), operand(std::move(operand_expr)) {
        pos = position;
    }

    /// Вид узла.
    [[nodiscard]] ExprKind kind() const noexcept override { return ExprKind::Unary; }

    Op op;
    ExprPtr operand;
};

/// Бинарная операция: арифметика, сравнение, логика, LIKE.
struct BinaryExpr final : Expr {
    /// Виды бинарных операций.
    enum class Op : std::uint8_t {
        Add,
        Sub,
        Mul,
        Div,
        Mod,
        Eq,
        NotEq,
        Lt,
        LtEq,
        Gt,
        GtEq,
        And,
        Or,
        Like,
        NotLike,
    };

    /// Создать бинарную операцию.
    BinaryExpr(Op operation, ExprPtr left_expr, ExprPtr right_expr, Position position)
        : op(operation), left(std::move(left_expr)), right(std::move(right_expr)) {
        pos = position;
    }

    /// Вид узла.
    [[nodiscard]] ExprKind kind() const noexcept override { return ExprKind::Binary; }

    Op op;
    ExprPtr left;
    ExprPtr right;
};

/// Проверка на NULL: `expr IS NULL` или `expr IS NOT NULL`.
struct IsNullExpr final : Expr {
    /// Создать проверку на NULL.
    IsNullExpr(ExprPtr operand_expr, bool is_negated, Position position)
        : operand(std::move(operand_expr)), negated(is_negated) {
        pos = position;
    }

    /// Вид узла.
    [[nodiscard]] ExprKind kind() const noexcept override { return ExprKind::IsNull; }

    ExprPtr operand;
    bool negated = false;
};

/// Проверка `expr [NOT] IN (значения...)`.
struct InExpr final : Expr {
    /// Создать IN/NOT IN.
    InExpr(ExprPtr operand_expr, std::vector<ExprPtr> list, bool is_negated, Position position)
        : operand(std::move(operand_expr)), values(std::move(list)), negated(is_negated) {
        pos = position;
    }

    /// Вид узла.
    [[nodiscard]] ExprKind kind() const noexcept override { return ExprKind::In; }

    ExprPtr operand;
    std::vector<ExprPtr> values;
    bool negated = false;
};

/// Проверка `expr [NOT] BETWEEN low AND high`.
struct BetweenExpr final : Expr {
    /// Создать BETWEEN/NOT BETWEEN.
    BetweenExpr(ExprPtr operand_expr, ExprPtr low_expr, ExprPtr high_expr, bool is_negated,
                Position position)
        : operand(std::move(operand_expr)),
          low(std::move(low_expr)),
          high(std::move(high_expr)),
          negated(is_negated) {
        pos = position;
    }

    /// Вид узла.
    [[nodiscard]] ExprKind kind() const noexcept override { return ExprKind::Between; }

    ExprPtr operand;
    ExprPtr low;
    ExprPtr high;
    bool negated = false;
};

/// Вызов функции: `COUNT(*)`, `LOWER(name)` и т. п.
struct FunctionCallExpr final : Expr {
    /// Создать вызов функции.
    FunctionCallExpr(std::string function_name,
                     std::vector<ExprPtr> function_args,
                     bool star_argument,
                     Position position)
        : name(std::move(function_name)),
          args(std::move(function_args)),
          star(star_argument) {
        pos = position;
    }

    /// Вид узла.
    [[nodiscard]] ExprKind kind() const noexcept override { return ExprKind::FunctionCall; }

    std::string name;
    std::vector<ExprPtr> args;
    bool star = false;  ///< true для COUNT(*)
};

/// Присоединение таблицы в FROM: `[INNER|LEFT [OUTER]] JOIN table [alias] ON expr`.
struct JoinClause {
    std::string table;
    std::string alias;
    bool left = false;
    ExprPtr on;
    Position pos;
};

/// Элемент списка SELECT: `*`, выражение и необязательный псевдоним.
struct SelectItem {
    bool star = false;
    ExprPtr expr;
    std::string alias;
    Position pos;
};

/// Элемент ORDER BY: выражение и направление.
struct OrderByItem {
    ExprPtr expr;
    bool descending = false;
    Position pos;
};

/// Определение колонки в CREATE TABLE.
struct ColumnDef {
    std::string name;
    TypeId type = TypeId::Invalid;
    std::size_t varchar_length = 0;  ///< длина для VARCHAR(n)
    bool not_null = false;
    bool primary_key = false;
    bool unique = false;
    bool has_default = false;
    ExprPtr default_value;
    Position pos;
};

/// Вид инструкции.
enum class StatementKind : std::uint8_t {
    CreateTable,
    DropTable,
    CreateIndex,
    DropIndex,
    DescribeTable,
    Insert,
    Select,
    Update,
    Delete,
    Explain,
    Begin,
    Commit,
    Rollback,
    Checkpoint,
};

/// Базовый узел инструкции.
struct Statement {
    /// Виртуальный деструктор.
    virtual ~Statement() = default;

    /// Вид инструкции.
    [[nodiscard]] virtual StatementKind kind() const noexcept = 0;

    Position pos;  ///< позиция первого ключевого слова
};

/// Умный указатель на инструкцию.
using StatementPtr = std::unique_ptr<Statement>;

/// `CREATE TABLE name (колонки...)`.
struct CreateTableStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::CreateTable; }

    std::string table;
    std::vector<ColumnDef> columns;
};

/// `DROP TABLE name`.
struct DropTableStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::DropTable; }

    std::string table;
};

/// `CREATE [UNIQUE] INDEX name ON table (column)`.
struct CreateIndexStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override {
        return StatementKind::CreateIndex;
    }

    std::string index_name;
    std::string table;
    std::string column;
    bool unique = false;
};

/// `DROP INDEX name`.
struct DropIndexStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::DropIndex; }

    std::string index_name;
};

/// `DESCRIBE name` / `DESC name`.
struct DescribeStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override {
        return StatementKind::DescribeTable;
    }

    std::string table;
};

/// `INSERT INTO name [(колонки)] VALUES (строки...)`.
struct InsertStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::Insert; }

    std::string table;
    std::vector<std::string> columns;              ///< пусто — все колонки по порядку
    std::vector<std::vector<ExprPtr>> rows;        ///< значения строк
};

/// `SELECT ... [FROM ...] [WHERE ...] [GROUP BY ...] [HAVING ...]`
/// `[ORDER BY ...] [LIMIT ...] [OFFSET ...]`.
struct SelectStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::Select; }

    bool distinct = false;
    std::vector<SelectItem> items;
    bool has_from = false;
    std::string from_table;
    std::string from_alias;
    std::vector<JoinClause> joins;
    ExprPtr where;
    std::vector<ExprPtr> group_by;
    ExprPtr having;
    std::vector<OrderByItem> order_by;
    bool has_limit = false;
    std::int64_t limit = 0;
    bool has_offset = false;
    std::int64_t offset = 0;
};

/// Одно присваивание в UPDATE: `колонка = выражение`.
struct UpdateAssignment {
    std::string column;
    ExprPtr value;
    Position pos;
};

/// `UPDATE table SET ... [WHERE ...]`.
struct UpdateStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::Update; }

    std::string table;
    std::vector<UpdateAssignment> assignments;
    ExprPtr where;
};

/// `DELETE FROM table [WHERE ...]`.
struct DeleteStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::Delete; }

    std::string table;
    ExprPtr where;
};

/// `EXPLAIN <инструкция>`.
struct ExplainStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::Explain; }

    StatementPtr statement;
};

/// `BEGIN` — начать транзакцию.
struct BeginStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::Begin; }
};

/// `COMMIT` — зафиксировать транзакцию.
struct CommitStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::Commit; }
};

/// `ROLLBACK` — откатить транзакцию.
struct RollbackStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::Rollback; }
};

/// `CHECKPOINT` — сбросить страницы и очистить WAL.
struct CheckpointStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override {
        return StatementKind::Checkpoint;
    }
};

}  // namespace minidb::sql
