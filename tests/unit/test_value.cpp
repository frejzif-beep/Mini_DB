// ============================================================================
//  Тесты: TypeId и Value
//
//  Проверяют создание значений и преобразования типов.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/type_id.hpp"
#include "minidb/common/value.hpp"

#include <string>
#include <string_view>

using minidb::TypeId;
using minidb::Value;

/// Значение INT: тип, доступ и печать.
MINIDB_TEST(value, integer) {
    const Value value = Value::make_int(42);
    CHECK_FALSE(value.is_null());
    CHECK_EQ(value.type(), TypeId::Int);
    CHECK_EQ(value.as_int(), 42);
    CHECK_EQ(value.to_string(), std::string{"42"});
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
