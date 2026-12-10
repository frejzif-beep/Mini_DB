// ============================================================================
//  Тесты: TypeId и Value
//
//  Проверяют имена и размеры типов, создание значений, числовое сравнение,
//  SQL-семантику NULL и преобразования типов.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/type_id.hpp"
#include "minidb/common/value.hpp"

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

/// Числа разных типов сравниваются между собой.
MINIDB_TEST(value, numeric_comparison) {
    CHECK_EQ(Value::make_int(1).compare(Value::make_int(2)).value(), -1);
    CHECK_EQ(Value::make_int(2).compare(Value::make_int(2)).value(), 0);
    CHECK_EQ(Value::make_bigint(3).compare(Value::make_int(2)).value(), 1);
    CHECK_EQ(Value::make_double(1.5).compare(Value::make_int(1)).value(), 1);
}

/// SQL-правила NULL и несовместимых типов.
MINIDB_TEST(value, sql_null_semantics) {
    CHECK_FALSE(Value::make_int(1).compare(Value::null()).has_value());
    CHECK_FALSE(Value::null().compare(Value::make_int(1)).has_value());
    CHECK_FALSE(Value::make_int(1).equals(Value::null()));
    CHECK_FALSE(Value::make_int(1).equals(Value::make_varchar("1")));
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

/// Ошибки преобразования: диапазон и нечисловая строка.
MINIDB_TEST(value, cast_errors) {
    auto too_big = Value::make_double(1e20).cast_to(TypeId::Int);
    CHECK_FALSE(too_big.ok());
    CHECK_EQ(too_big.status().code(), minidb::StatusCode::TypeMismatch);

    auto bad_text = Value::make_varchar("abc").cast_to(TypeId::Int);
    CHECK_FALSE(bad_text.ok());
    CHECK_EQ(bad_text.status().code(), minidb::StatusCode::TypeMismatch);
}
