// ============================================================================
//  Тесты: кодирование кортежей
//
//  Проверяют null-битмап, все типы, кириллицу и ошибку неверного числа
//  значений.
// ============================================================================

#include "framework.hpp"

#include "minidb/catalog/column.hpp"
#include "minidb/catalog/schema.hpp"
#include "minidb/common/status.hpp"
#include "minidb/common/value.hpp"
#include "minidb/storage/tuple_codec.hpp"

#include <cstdint>
#include <string>
#include <vector>

using minidb::Column;
using minidb::Schema;
using minidb::StatusCode;
using minidb::TupleCodec;
using minidb::TypeId;
using minidb::Value;

namespace {

/// Колонка с именем и типом.
Column make_column(std::string name, TypeId type, std::size_t varchar_length = 0,
                   bool not_null = false) {
    Column column;
    column.name = std::move(name);
    column.type = type;
    column.varchar_length = varchar_length;
    column.not_null = not_null;
    return column;
}

/// Схема для проверки всех типов.
Schema full_schema() {
    return Schema({
        make_column("id", TypeId::Int, 0, true),
        make_column("big", TypeId::BigInt),
        make_column("score", TypeId::Double),
        make_column("flag", TypeId::Bool),
        make_column("name", TypeId::Varchar, 20),
    });
}

}  // namespace

/// Все типы кодируются и декодируются без потерь.
MINIDB_TEST(tuple_codec, roundtrip_all_types) {
    const Schema schema = full_schema();
    const std::vector<Value> values{
        Value::make_int(42),
        Value::make_bigint(9000000000LL),
        Value::make_double(1.5),
        Value::make_bool(true),
        Value::make_varchar("Анна"),
    };

    auto encoded = TupleCodec::encode(schema, values);
    CHECK_TRUE(encoded.ok());

    auto decoded = TupleCodec::decode(schema, encoded.value());
    CHECK_TRUE(decoded.ok());
    CHECK_EQ(decoded.value().size(), std::size_t{5});
    CHECK_EQ(decoded.value()[0].as_int(), std::int32_t{42});
    CHECK_EQ(decoded.value()[1].as_bigint(), std::int64_t{9000000000LL});
    CHECK_EQ(decoded.value()[2].as_double(), 1.5);
    CHECK_TRUE(decoded.value()[3].as_bool());
    CHECK_EQ(decoded.value()[4].as_varchar(), std::string{"Анна"});
}

/// NULL сохраняется через null-битмап.
MINIDB_TEST(tuple_codec, null_roundtrip) {
    const Schema schema = full_schema();
    const std::vector<Value> values{
        Value::make_int(1),
        Value::null(),
        Value::null(),
        Value::make_bool(false),
        Value::null(),
    };

    auto encoded = TupleCodec::encode(schema, values);
    CHECK_TRUE(encoded.ok());
    auto decoded = TupleCodec::decode(schema, encoded.value());
    CHECK_TRUE(decoded.ok());
    CHECK_TRUE(decoded.value()[1].is_null());
    CHECK_TRUE(decoded.value()[2].is_null());
    CHECK_TRUE(decoded.value()[4].is_null());
    CHECK_FALSE(decoded.value()[3].as_bool());
}

/// Неверное число значений — ошибка.
MINIDB_TEST(tuple_codec, wrong_value_count) {
    const Schema schema = full_schema();
    const std::vector<Value> values{Value::make_int(1)};

    const auto result = TupleCodec::encode(schema, values);
    CHECK_FALSE(result.ok());
    CHECK_EQ(result.status().code(), StatusCode::InvalidArgument);
}
