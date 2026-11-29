// ============================================================================
//  Тесты: TypeId и Value
//
//  Проверяют имена и размеры типов, создание значений, форматирование,
//  числовое и текстовое сравнение, SQL-семантику NULL, полный порядок
//  и равенство между числовыми типами.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/type_id.hpp"
#include "minidb/common/value.hpp"

#include <compare>
#include <string>
#include <string_view>

using minidb::TypeId;
using minidb::Value;

/// Имена типов, их размеры и категории.
MINIDB_TEST(type_id, names_and_sizes) {
    CHECK_EQ(minidb::type_name(TypeId::Int), std::string_view{"INT"});
    CHECK_EQ(minidb::type_name(TypeId::BigInt), std::string_view{"BIGINT"});
    CHECK_EQ(minidb::type_name(TypeId::Double), std::string_view{"DOUBLE"});
    CHECK_EQ(minidb::type_name(TypeId::Bool), std::string_view{"BOOL"});
    CHECK_EQ(minidb::type_name(TypeId::Varchar), std::string_view{"VARCHAR"});
    CHECK_EQ(minidb::type_name(TypeId::Invalid), std::string_view{"INVALID"});

    CHECK_EQ(minidb::fixed_size(TypeId::Int), std::size_t{4});
    CHECK_EQ(minidb::fixed_size(TypeId::BigInt), std::size_t{8});
    CHECK_EQ(minidb::fixed_size(TypeId::Double), std::size_t{8});
    CHECK_EQ(minidb::fixed_size(TypeId::Bool), std::size_t{1});
    CHECK_EQ(minidb::fixed_size(TypeId::Varchar), std::size_t{0});

    CHECK(minidb::is_integer(TypeId::Int));
    CHECK(minidb::is_numeric(TypeId::Double));
    CHECK_FALSE(minidb::is_numeric(TypeId::Varchar));
    CHECK_FALSE(minidb::is_valid(TypeId::Invalid));
    CHECK(minidb::is_fixed_size(TypeId::Bool));
    CHECK_FALSE(minidb::is_fixed_size(TypeId::Varchar));
}

/// NULL: тип Invalid, печать "NULL", несравним даже с собой.
MINIDB_TEST(value, null_value) {
    const Value value;
    CHECK(value.is_null());
    CHECK_EQ(value.type(), TypeId::Invalid);
    CHECK_EQ(value.to_string(), std::string{"NULL"});
    CHECK_FALSE(value.equals(Value::null()));
    CHECK_FALSE(value.compare(Value::null()).has_value());
}

/// Значение INT: тип, доступ и печать.
MINIDB_TEST(value, integer) {
    const Value value = Value::make_int(42);
    CHECK_FALSE(value.is_null());
    CHECK_EQ(value.type(), TypeId::Int);
    CHECK_EQ(value.as_int(), 42);
    CHECK_EQ(value.to_string(), std::string{"42"});
}

/// BIGINT и DOUBLE: значения и кратчайшая запись дробей.
MINIDB_TEST(value, bigint_and_double) {
    const Value big = Value::make_bigint(5'000'000'000);
    CHECK_EQ(big.type(), TypeId::BigInt);
    CHECK_EQ(big.as_bigint(), 5'000'000'000);
    CHECK_EQ(big.to_string(), std::string{"5000000000"});

    CHECK_EQ(Value::make_double(1.5).to_string(), std::string{"1.5"});
    CHECK_EQ(Value::make_double(2.0).to_string(), std::string{"2"});
    CHECK_EQ(Value::make_double(0.1).to_string(), std::string{"0.1"});
}

/// BOOL печатается как TRUE/FALSE, строка — как есть.
MINIDB_TEST(value, bool_and_text) {
    CHECK_EQ(Value::make_bool(true).to_string(), std::string{"TRUE"});
    CHECK_EQ(Value::make_bool(false).to_string(), std::string{"FALSE"});

    const Value text = Value::make_varchar("привет");
    CHECK_EQ(text.type(), TypeId::Varchar);
    CHECK_EQ(text.as_varchar(), std::string{"привет"});
    CHECK_EQ(text.to_string(), std::string{"привет"});

    const Value from_view = Value::make_varchar(std::string_view{"мир"});
    CHECK_EQ(from_view.as_varchar(), std::string{"мир"});
}

/// Числа разных типов сравниваются между собой.
MINIDB_TEST(value, numeric_comparison) {
    CHECK_EQ(Value::make_int(1).compare(Value::make_int(2)).value(), -1);
    CHECK_EQ(Value::make_int(2).compare(Value::make_int(2)).value(), 0);
    CHECK_EQ(Value::make_bigint(3).compare(Value::make_int(2)).value(), 1);
    CHECK_EQ(Value::make_double(1.5).compare(Value::make_int(1)).value(), 1);
    CHECK_EQ(Value::make_int(2).compare(Value::make_double(2.5)).value(), -1);
}

/// SQL-правила NULL и несовместимых типов.
MINIDB_TEST(value, sql_null_semantics) {
    CHECK_FALSE(Value::make_int(1).compare(Value::null()).has_value());
    CHECK_FALSE(Value::null().compare(Value::make_int(1)).has_value());
    CHECK_FALSE(Value::make_int(1).equals(Value::null()));
    CHECK_FALSE(Value::make_int(1).equals(Value::make_varchar("1")));
}

/// Сравнение строк и логических значений.
MINIDB_TEST(value, text_comparison) {
    CHECK_EQ(Value::make_varchar("a").compare(Value::make_varchar("b")).value(), -1);
    CHECK_EQ(Value::make_varchar("b").compare(Value::make_varchar("b")).value(), 0);
    CHECK_EQ(Value::make_varchar("c").compare(Value::make_varchar("b")).value(), 1);
    CHECK_EQ(Value::make_bool(false).compare(Value::make_bool(true)).value(), -1);
}

/// Полный порядок: NULL < числа < BOOL < строки.
MINIDB_TEST(value, total_order_ranks_types) {
    const Value null_value;
    const Value number = Value::make_int(1);
    const Value flag = Value::make_bool(true);
    const Value text = Value::make_varchar("a");

    CHECK(null_value.total_order(number) == std::strong_ordering::less);
    CHECK(number.total_order(flag) == std::strong_ordering::less);
    CHECK(flag.total_order(text) == std::strong_ordering::less);
    CHECK(text.total_order(null_value) == std::strong_ordering::greater);
    CHECK(number.total_order(Value::make_int(1)) == std::strong_ordering::equal);
}

/// Равенство между числовыми типами и обычными значениями.
MINIDB_TEST(value, cross_type_equality) {
    CHECK(Value::make_int(1).equals(Value::make_bigint(1)));
    CHECK(Value::make_double(1.0).equals(Value::make_int(1)));
    CHECK(Value::make_varchar("a").equals(Value::make_varchar("a")));
    CHECK_FALSE(Value::make_varchar("a").equals(Value::make_varchar("b")));
    CHECK(Value::make_int(1) == Value::make_bigint(1));
    CHECK(Value::make_int(1) != Value::make_int(2));
}

/// INT преобразуется в BIGINT и DOUBLE.
MINIDB_TEST(value, cast_int_to_wider_numbers) {
    auto big = Value::make_int(42).cast_to(TypeId::BigInt);
    CHECK(big.ok());
    CHECK_EQ(big.value().type(), TypeId::BigInt);
    CHECK_EQ(big.value().as_bigint(), std::int64_t{42});

    auto real = Value::make_int(42).cast_to(TypeId::Double);
    CHECK(real.ok());
    CHECK_EQ(real.value().type(), TypeId::Double);
    CHECK_EQ(real.value().as_double(), 42.0);
}

/// DOUBLE к целым типам отбрасывает дробную часть.
MINIDB_TEST(value, cast_double_to_integer_truncates) {
    auto integer = Value::make_double(3.9).cast_to(TypeId::Int);
    CHECK(integer.ok());
    CHECK_EQ(integer.value().as_int(), std::int32_t{3});

    auto big = Value::make_double(-7.9).cast_to(TypeId::BigInt);
    CHECK(big.ok());
    CHECK_EQ(big.value().as_bigint(), std::int64_t{-7});
}

/// Числа и BOOL преобразуются друг в друга.
MINIDB_TEST(value, cast_numbers_and_bool) {
    auto yes = Value::make_int(5).cast_to(TypeId::Bool);
    CHECK(yes.ok());
    CHECK_TRUE(yes.value().as_bool());

    auto no = Value::make_double(0.0).cast_to(TypeId::Bool);
    CHECK(no.ok());
    CHECK_FALSE(no.value().as_bool());

    auto one = Value::make_bool(true).cast_to(TypeId::Int);
    CHECK(one.ok());
    CHECK_EQ(one.value().as_int(), std::int32_t{1});
}

/// Строка разбирается в число, а число печатается в строку.
MINIDB_TEST(value, cast_text_and_number) {
    auto integer = Value::make_varchar("42").cast_to(TypeId::Int);
    CHECK(integer.ok());
    CHECK_EQ(integer.value().as_int(), std::int32_t{42});

    auto real = Value::make_varchar("1.5").cast_to(TypeId::Double);
    CHECK(real.ok());
    CHECK_EQ(real.value().as_double(), 1.5);

    auto text = Value::make_int(42).cast_to(TypeId::Varchar);
    CHECK(text.ok());
    CHECK_EQ(text.value().as_varchar(), std::string{"42"});
}

/// Строка в BOOL: true/false/1/0.
MINIDB_TEST(value, cast_text_to_bool) {
    auto yes = Value::make_varchar("true").cast_to(TypeId::Bool);
    CHECK(yes.ok());
    CHECK_TRUE(yes.value().as_bool());

    auto no = Value::make_varchar("FALSE").cast_to(TypeId::Bool);
    CHECK(no.ok());
    CHECK_FALSE(no.value().as_bool());

    CHECK(Value::make_varchar("1").cast_to(TypeId::Bool).value().as_bool());
    CHECK_FALSE(Value::make_varchar("0").cast_to(TypeId::Bool).value().as_bool());

    auto bad = Value::make_varchar("yes").cast_to(TypeId::Bool);
    CHECK_FALSE(bad.ok());
    CHECK_EQ(bad.status().code(), minidb::StatusCode::TypeMismatch);
}

/// NULL остаётся NULL при любом преобразовании.
MINIDB_TEST(value, cast_null_stays_null) {
    auto result = Value::null().cast_to(TypeId::Int);
    CHECK(result.ok());
    CHECK_TRUE(result.value().is_null());
}

/// Ошибки преобразования: диапазон и нечисловая строка.
MINIDB_TEST(value, cast_errors) {
    auto too_big = Value::make_double(1e20).cast_to(TypeId::Int);
    CHECK_FALSE(too_big.ok());
    CHECK_EQ(too_big.status().code(), minidb::StatusCode::TypeMismatch);

    auto bad_text = Value::make_varchar("abc").cast_to(TypeId::Int);
    CHECK_FALSE(bad_text.ok());
    CHECK_EQ(bad_text.status().code(), minidb::StatusCode::TypeMismatch);

    auto invalid_target = Value::make_int(1).cast_to(TypeId::Invalid);
    CHECK_FALSE(invalid_target.ok());
}

/// SQL-литерал: кавычки, TRUE/FALSE, NULL.
MINIDB_TEST(value, sql_literals) {
    CHECK_EQ(Value::null().to_sql_literal(), std::string{"NULL"});
    CHECK_EQ(Value::make_int(42).to_sql_literal(), std::string{"42"});
    CHECK_EQ(Value::make_double(1.5).to_sql_literal(), std::string{"1.5"});
    CHECK_EQ(Value::make_bool(true).to_sql_literal(), std::string{"TRUE"});
    CHECK_EQ(Value::make_varchar("it's").to_sql_literal(), std::string{"'it''s'"});
}
