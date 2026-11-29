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

/// Элемент списка SELECT: `*`, выражение и необязательный псевдоним.
struct SelectItem {
    bool star = false;
    ExprPtr expr;
    std::string alias;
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
    DescribeTable,
    Insert,
    Select,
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

/// `SELECT ... [FROM ...] [WHERE ...]`.
struct SelectStmt final : Statement {
    /// Вид инструкции.
    [[nodiscard]] StatementKind kind() const noexcept override { return StatementKind::Select; }

    bool distinct = false;
    std::vector<SelectItem> items;
    bool has_from = false;
    std::string from_table;
    std::string from_alias;
    ExprPtr where;
};

}  // namespace minidb::sql
