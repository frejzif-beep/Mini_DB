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

MINIDB_TEST(value, null_value) {
    const Value value;
    CHECK(value.is_null());
    CHECK_EQ(value.type(), TypeId::Invalid);
    CHECK_EQ(value.to_string(), std::string{"NULL"});
    CHECK_FALSE(value.equals(Value::null()));
    CHECK_FALSE(value.compare(Value::null()).has_value());
}

MINIDB_TEST(value, integer) {
    const Value value = Value::make_int(42);
    CHECK_FALSE(value.is_null());
    CHECK_EQ(value.type(), TypeId::Int);
    CHECK_EQ(value.as_int(), 42);
    CHECK_EQ(value.to_string(), std::string{"42"});
}

MINIDB_TEST(value, bigint_and_double) {
    const Value big = Value::make_bigint(5'000'000'000);
    CHECK_EQ(big.type(), TypeId::BigInt);
    CHECK_EQ(big.as_bigint(), 5'000'000'000);
    CHECK_EQ(big.to_string(), std::string{"5000000000"});

    CHECK_EQ(Value::make_double(1.5).to_string(), std::string{"1.5"});
    CHECK_EQ(Value::make_double(2.0).to_string(), std::string{"2"});
    CHECK_EQ(Value::make_double(0.1).to_string(), std::string{"0.1"});
}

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

MINIDB_TEST(value, numeric_comparison) {
    CHECK_EQ(Value::make_int(1).compare(Value::make_int(2)).value(), -1);
    CHECK_EQ(Value::make_int(2).compare(Value::make_int(2)).value(), 0);
    CHECK_EQ(Value::make_bigint(3).compare(Value::make_int(2)).value(), 1);
    CHECK_EQ(Value::make_double(1.5).compare(Value::make_int(1)).value(), 1);
    CHECK_EQ(Value::make_int(2).compare(Value::make_double(2.5)).value(), -1);
}

MINIDB_TEST(value, sql_null_semantics) {
    CHECK_FALSE(Value::make_int(1).compare(Value::null()).has_value());
    CHECK_FALSE(Value::null().compare(Value::make_int(1)).has_value());
    CHECK_FALSE(Value::make_int(1).equals(Value::null()));
    CHECK_FALSE(Value::make_int(1).equals(Value::make_varchar("1")));
}

MINIDB_TEST(value, text_comparison) {
    CHECK_EQ(Value::make_varchar("a").compare(Value::make_varchar("b")).value(), -1);
    CHECK_EQ(Value::make_varchar("b").compare(Value::make_varchar("b")).value(), 0);
    CHECK_EQ(Value::make_varchar("c").compare(Value::make_varchar("b")).value(), 1);
    CHECK_EQ(Value::make_bool(false).compare(Value::make_bool(true)).value(), -1);
}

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

MINIDB_TEST(value, cross_type_equality) {
    CHECK(Value::make_int(1).equals(Value::make_bigint(1)));
    CHECK(Value::make_double(1.0).equals(Value::make_int(1)));
    CHECK(Value::make_varchar("a").equals(Value::make_varchar("a")));
    CHECK_FALSE(Value::make_varchar("a").equals(Value::make_varchar("b")));
    CHECK(Value::make_int(1) == Value::make_bigint(1));
    CHECK(Value::make_int(1) != Value::make_int(2));
}
