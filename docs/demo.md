# Ручная проверка и демо (этап 5)

Этап 5 — это **B+Tree-индексы**. MiniDB хранит индекс в обычных страницах файла,
умеет точечный и диапазонный поиск, автоматически создаёт уникальный индекс для
`PRIMARY KEY` и `UNIQUE`, поддерживает индексы при `INSERT`/`UPDATE`/`DELETE`
и выбирает `IndexScan` вместо `SeqScan` для подходящего предиката. Индексы
видны в `EXPLAIN` и `.indexes` и переживают перезапуск процесса.

Ниже — команды и реальные ожидаемые выводы (Windows 11, GCC 15.2.0, CMake 4.3.1).

---

## 0. Подготовка

```bat
scripts\build.bat
```

Ожидаемо: сообщения CMake, затем `[100%] Built target ...` и
`Сборка завершена. Бинарник: build-mingw\minidb.exe`.

---

## 1. Версия — 5 секунд

```bat
build-mingw\minidb.exe --version
```

```
MiniDB 0.1.0 (Debug, GCC 15.2.0, C++20)
```

**Что сказать:** «Программа собирается, знает версию и стандарт языка».

---

## 2. Индексы на реальном файле: IndexScan и CREATE/DROP INDEX

```bat
del data\stage5.mdb
build-mingw\minidb.exe --no-color data\stage5.mdb -f tests\sql\stage5_demo.sql
```

```
OK  CREATE TABLE orders  ·  колонок 3  ·  таблица добавлена в каталог  ·  0.003 c
OK  INSERT orders  ·  строк вставлено 5  ·  0.001 c
Project [*]
└─ Filter ((id = 3))
   └─ IndexScan orders using idx_orders_id
OK  EXPLAIN  ·  0.000 c
+----+----------+--------+
| id | customer | amount |
+----+----------+--------+
|  3 | Вера     |    150 |
+----+----------+--------+
OK  SELECT  ·  строк: 1  ·  IndexScan orders using idx_orders_id  ·  страниц: 1  ·  0.000 c
OK  CREATE INDEX idx_orders_customer  ·  колонка customer  ·  обычный  ·  0.001 c
Project [id]
└─ Filter ((customer = 'Анна'))
   └─ IndexScan orders using idx_orders_customer
OK  EXPLAIN  ·  0.000 c
+----+
| id |
+----+
|  1 |
|  4 |
+----+
OK  SELECT  ·  строк: 2  ·  IndexScan orders using idx_orders_customer  ·  страниц: 2  ·  0.000 c
OK  CREATE INDEX idx_orders_amount  ·  колонка amount  ·  уникальный  ·  0.001 c
Project [id]
└─ Filter ((amount > 100))
   └─ IndexScan orders using idx_orders_amount
OK  EXPLAIN  ·  0.000 c
+----+
| id |
+----+
|  1 |
|  3 |
|  4 |
+----+
OK  SELECT  ·  строк: 3  ·  IndexScan orders using idx_orders_amount  ·  страниц: 3  ·  0.000 c
OK  DROP INDEX idx_orders_amount  ·  таблица orders  ·  0.001 c
OK  DROP INDEX idx_orders_customer  ·  таблица orders  ·  0.001 c
Project [id]
└─ Filter ((customer = 'Анна'))
   └─ SeqScan orders
OK  EXPLAIN  ·  0.000 c
+----------+
| COUNT(*) |
+----------+
|        5 |
+----------+
OK  SELECT  ·  строк: 1  ·  SeqScan  ·  страниц: 1  ·  0.000 c
```

**Что сказать:** «`PRIMARY KEY` сразу создал уникальный индекс `idx_orders_id`.
`EXPLAIN` показывает `IndexScan` для точечного условия `id = 3`. Затем мы
создали обычный индекс по `customer` и уникальный по `amount`: поиск
`customer = 'Анна'` и диапазон `amount > 100` тоже идут через индекс. После
`DROP INDEX` планировщик честно возвращается к `SeqScan`».

---

## 3. Главное: индекс переживает перезапуск

Процесс уже завершился. Запускаем **новый** процесс на том же файле:

```bat
build-mingw\minidb.exe --no-color data\stage5.mdb -f tests\sql\stage5_reopen.sql
```

```
Project [*]
└─ Filter ((id = 3))
   └─ IndexScan orders using idx_orders_id
OK  EXPLAIN  ·  0.000 c
+----+----------+--------+
| id | customer | amount |
+----+----------+--------+
|  3 | Вера     |    150 |
+----+----------+--------+
OK  SELECT  ·  строк: 1  ·  IndexScan orders using idx_orders_id  ·  страниц: 1  ·  0.000 c
+----------+
| COUNT(*) |
+----------+
|        5 |
+----------+
OK  SELECT  ·  строк: 1  ·  SeqScan  ·  страниц: 1  ·  0.000 c
```

**Что сказать:** «Это новый процесс. Он прочитал каталог версии 2, нашёл
`root_page_id` индекса `PRIMARY KEY` и снова использует `IndexScan`.
Корень индекса и его страницы сохранены в файле».

---

## 4. Список индексов и статистика в REPL

```bat
build-mingw\minidb.exe --no-color data\stage5.mdb < tests\sql\stage5_repl_input.txt
```

```
Индексы (3):
  idx_orders_id  ·  orders  ·  id  ·  UNIQUE
  idx_orders_customer  ·  orders  ·  customer
  idx_orders_amount  ·  orders  ·  amount  ·  UNIQUE
Project [*]
└─ Filter ((id = 3))
   └─ IndexScan orders using idx_orders_id
OK  EXPLAIN  ·  0.000 c
+----+----------+--------+
| id | customer | amount |
+----+----------+--------+
|  3 | Вера     |    150 |
+----+----------+--------+
OK  SELECT  ·  строк: 1  ·  IndexScan orders using idx_orders_id  ·  страниц: 1  ·  0.000 c
БД:               data\stage5.mdb  (6 страниц)
Буферный пул:     16384 стр., в кэше 3, грязных 0, hit rate 40.0%
Последний запрос: 0.000 c, страниц 1, строк 1
План:             SELECT  ·  строк: 1  ·  IndexScan orders using idx_orders_id  ·  страниц: 1
```

**Что сказать:** «`.indexes` печатает имя, таблицу, колонку и признак `UNIQUE`.
`.stats` показывает, что точечный запрос прочитал одну страницу, а план
подтверждает `IndexScan`».

---

## 5. Уникальность: ожидаемая ошибка

```bat
del data\stage5_unique.mdb
build-mingw\minidb.exe --no-color data\stage5_unique.mdb -f tests\sql\stage5_unique.sql
```

```
OK  CREATE TABLE codes  ·  колонок 2  ·  таблица добавлена в каталог  ·  0.002 c
OK  INSERT codes  ·  строк вставлено 3  ·  0.000 c
OK  CREATE INDEX idx_codes_code  ·  колонка code  ·  уникальный  ·  0.002 c
+----+------+
| id | code |
+----+------+
|  2 |  200 |
+----+------+
OK  SELECT  ·  строк: 1  ·  IndexScan codes using idx_codes_code  ·  страниц: 1  ·  0.000 c
ОШИБКА E-CONST-03: нарушение уникальности индекса "idx_codes_code": значение 200 уже существует
```

**Что сказать:** «Последняя вставка специально повторяет значение 200.
Уникальный индекс её отклоняет с понятной ошибкой `E-CONST-03`, строка в
таблицу не попадает».

---

## 6. Все тесты

```bat
scripts\test.bat
```

```
...
1/1 Test #1: minidb_tests .....................   Passed

100% tests passed, 0 tests failed out of 1
...
Все тесты пройдены.
```

Прямой запуск тестового бинарника показывает каждый тест:

```bat
build-mingw\minidb_tests.exe
```

```
...
Итого: 227 пройдено, 0 провалено (3511 ms)
```

**Что сказать:** «227 тестов: 214 с этапов 0–4 и 13 новых. Новые проверяют
B+Tree (вставка, поиск, диапазон, удаление, 10 000 ключей, строковые ключи)
и сквозные сценарии индексов: авто-индекс `PRIMARY KEY`, уникальность,
`CREATE/DROP INDEX`, обслуживание при `UPDATE`/`DELETE`, диапазонный
`IndexScan` и перезапуск».

---

## 7. Приёмка этапа: 100 000 строк и перезапуск

```bat
build-mingw\minidb_tests.exe --filter=storage_stress
```

```
[ RUN      ] storage_stress.insert_100k_and_reopen
[       OK ] storage_stress.insert_100k_and_reopen (2632 ms)
Итого: 1 пройдено, 0 провалено, 226 пропущено (2632 ms)
```

Тест вставляет 100 000 строк, закрывает файл, открывает его снова и проверяет
`COUNT(*) = 100000`. В Release-сборке это занимает около 2.6 секунды (в Debug
дольше из-за обслуживания индекса `PRIMARY KEY`).

Дополнительно можно показать тесты этапа 5:

```bat
build-mingw\minidb_tests.exe --filter=bplus_tree
build-mingw\minidb_tests.exe --filter=database_stage5
```

---

## 8. Строгая Release-сборка

```bat
cmake -S . -B build-werror-stage5 -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DMINIDB_WERROR=ON
cmake --build build-werror-stage5 -j
build-werror-stage5\minidb_tests.exe
```

Ожидаемо: сборка без предупреждений и `227 пройдено, 0 провалено`.

**Что сказать:** «Флаг `MINIDB_WERROR=ON` превращает любое предупреждение
компилятора в ошибку. Release-сборка проходит — код чистый».

---

## 9. Порядок демонстрации на 3 минуты

1. `--version` — 5 секунд: программа собирается и запускается.
2. `-f tests\sql\stage5_demo.sql` — 50 секунд: авто-индекс `PRIMARY KEY`,
   `CREATE INDEX`, `CREATE UNIQUE INDEX`, `IndexScan`, `DROP INDEX`, `SeqScan`.
3. `-f tests\sql\stage5_reopen.sql` — 20 секунд: **новый процесс** использует
   сохранённый индекс.
4. `data\stage5.mdb < tests\sql\stage5_repl_input.txt` — 25 секунд:
   `.indexes`, `EXPLAIN`, `.stats`.
5. `-f tests\sql\stage5_unique.sql` — 15 секунд: ожидаемое нарушение
   уникальности `E-CONST-03`.
6. `--filter=storage_stress` — 10 секунд: 100 000 строк и перезапуск.
7. `scripts\test.bat` — 30 секунд: 227 тестов, все зелёные.
8. Показать `CHANGELOG.md`, `docs/sql-grammar.md`, `docs/storage-format.md` —
   30 секунд.

Итого около 2–3 минут без спешки.

---

## 10. Чего сейчас нет (чтобы не обещать лишнего)

- Нет `JOIN`, `GROUP BY`, `HAVING`, `SUM/AVG/MIN/MAX` — это этап 6.
- Планировщик использует индекс только для простого предиката
  `колонка <оп> литерал` (включая `AND`); `OR`, `IN`, `BETWEEN` и `LIKE`
  пока идут через `SeqScan`.
- Нет транзакций и WAL: `BEGIN/COMMIT/ROLLBACK` и восстановление после `kill` —
  этап 7. При штатном закрытии данные и индексы сохраняются.
- Rebalance B+Tree при удалении упрощён: пустые листья удаляются, корень
  схлопывается; полноценное слияние узлов оставлено как развитие.
- Подзапросы, `CAST` и `DATE/TIMESTAMP` пока не поддерживаются.
