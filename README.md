# MiniDB

Мини-СУБД на C++20: собственный формат хранения на диске, подмножество SQL,
B+Tree-индексы, транзакции с WAL и восстановлением после сбоя, консольный REPL.

**Этап 8 завершён. Следующий этап — 9 (тесты, бенчмарки, устойчивость).**

## Что уже работает

- Сборка проекта через CMake, библиотека ядра `minidb_core` и клиент `minidb.exe`.
- Модуль `common`: коды ошибок `Status`, `Result<T>`, типы `TypeId`, значения `Value`,
  потокобезопасный логгер с уровнями, преобразования типов, byte I/O и CRC32.
- SQL-фронтенд: лексер, парсер рекурсивным спуском, AST для `CREATE TABLE`, `DROP TABLE`,
  `DESCRIBE`, `INSERT`, `SELECT`, `UPDATE`, `DELETE`, `EXPLAIN` и выражений;
  ошибки с кодом, строкой, позицией и `^`.
- Каталог таблиц: `CREATE TABLE` / `DROP TABLE` / `DESCRIBE`, проверки DDL,
  `DEFAULT`, `PRIMARY KEY`, `NOT NULL`, `UNIQUE`, `VARCHAR(n)`.
- **Storage engine:** файл `*.mdb`, страницы 4 КБ, slotted-страницы, CRC32,
  `DiskManager`, буферный пул с Clock-вытеснением, `TableHeap`, `FreeSpaceMap`,
  free list и переиспользование страниц после `DROP TABLE`.
- **Персистентность:** каталог и строки сохраняются в файл и читаются после
  перезапуска процесса. `INSERT`, `UPDATE` и `DELETE` меняют данные на диске.
- **DML-исполнитель:** `WHERE` со всей SQL-логикой (`AND/OR/NOT`, сравнения,
  `IS NULL`, `LIKE`/`NOT LIKE`, `IN`/`NOT IN`, `BETWEEN`/`NOT BETWEEN`),
  `ORDER BY` по нескольким колонкам, `LIMIT/OFFSET`, `DISTINCT`, `UPDATE` и
  `DELETE`, функции `LOWER`, `UPPER`, `LENGTH`, `ABS`.
- **`Binder` и `EXPLAIN`:** проверка колонок и типов до выполнения, дерево плана
  (`SeqScan`, `IndexScan`, `Filter`, `Project`, `Sort`, `Distinct`, `Limit`,
  `Update`, `Delete`), `.stats` с временем, страницами и попаданиями в кэш,
  `.explain on|off`.
- **B+Tree-индексы:** дисковые узлы в страницах, точечный и диапазонный поиск,
  `CREATE [UNIQUE] INDEX` / `DROP INDEX`, авто-индексы для `PRIMARY KEY` и
  `UNIQUE`, проверка уникальности, обслуживание индексов при
  `INSERT`/`UPDATE`/`DELETE`, выбор `IndexScan` в планировщике и `.indexes`.
- **Агрегация и JOIN:** `COUNT/SUM/AVG/MIN/MAX`, `GROUP BY`, `HAVING`,
  `INNER JOIN` (hash для равенства, nested loop иначе), `LEFT JOIN`, алиасы
  таблиц и `t.col`, `ORDER BY` по агрегату.
- **Транзакции и WAL:** `BEGIN`, `COMMIT`, `ROLLBACK`, `CHECKPOINT`, журнал
  упреждающей записи с образами страниц «до»/«после», CRC32 и обработка обрыва
  последней записи (torn write), восстановление при открытии БД (redo
  зафиксированных, undo незафиксированных). Автозафиксированный DML сбрасывает
  страницы сразу; явная транзакция пишет WAL.
- **Блокировки и многопоточность:** `LockManager` с блокировками ресурсов
  shared/exclusive, очередью ожидания, таймаутом (`E-TXN-03`) и обнаружением
  взаимных блокировок (`E-TXN-04`). Явная транзакция держит блокировки таблиц
  до `COMMIT`/`ROLLBACK`; автозафиксированные инструкции безопасны при
  параллельных потоках; `.stats` показывает счётчики блокировок.
- Интерактивный REPL: `minidb>` / `minidb->`, многострочный ввод, история,
  `.help`, `.history`, `.read`, `.tables` (с числом строк), `.schema`, `.indexes`,
  `.stats`, `.explain`, `.quit`; режимы `-c` и `-f`.
- Тестовый микро-фреймворк и 261 unit-тест на `Status`, `Result`, `Value`,
  `TypeId`, логирование, лексер, парсер, схему, каталог, DDL, страницы,
  DiskManager, буферный пул, TableHeap, кодек кортежей, форматтер, `Binder`,
  вычислитель выражений, B+Tree, агрегаты, JOIN, транзакции, WAL, блокировки
  и Database.

DDL, `INSERT`/`SELECT`, `UPDATE` и `DELETE` выполняются на реальном файле;
транзакции и восстановление после сбоя работают через WAL; параллельные
потоки защищены блокировками.

## Требования

| Компонент | Версия |
|-----------|--------|
| Компилятор | GCC ≥ 13 (проверено на GCC 15.2.0, MinGW-w64) или MSVC ≥ 19.35 |
| CMake | ≥ 3.20 (проверено на 4.3.1) |
| Генератор | `MinGW Makefiles` |

## Сборка

```bat
scripts\build.bat
```

или вручную:

```bat
cmake -S . -B build-mingw -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Debug
cmake --build build-mingw -j
```

Результат: `build-mingw\minidb.exe`.

Полезные опции CMake:

| Опция | По умолчанию | Назначение |
|-------|--------------|------------|
| `MINIDB_BUILD_TESTS` | ON | собирать тесты |
| `MINIDB_BUILD_BENCH` | OFF | собирать бенчмарки |
| `MINIDB_WERROR` | OFF | предупреждения как ошибки |
| `MINIDB_ENABLE_SANITIZERS` | OFF | ASan/UBSan (GCC/Clang) |

## Запуск

```bat
build-mingw\minidb.exe --version
build-mingw\minidb.exe --help
```

Пример вывода версии:

```
MiniDB 0.1.0 (Debug, GCC 15.2.0, C++20)
```

### Интерактивная консоль

```bat
build-mingw\minidb.exe data\demo.mdb
```

```
minidb> CREATE TABLE users (
minidb->     id INT PRIMARY KEY,
minidb->     name VARCHAR(50) NOT NULL,
minidb->     age INT DEFAULT 18
minidb-> );
OK  CREATE TABLE users  ·  колонок 3  ·  таблица добавлена в каталог  ·  0.003 c

minidb> INSERT INTO users (id, name) VALUES (1, 'Анна'), (2, 'Борис');
OK  INSERT users  ·  строк вставлено 2  ·  0.001 c

minidb> SELECT * FROM users;
+----+-------+-----+
| id | name  | age |
+----+-------+-----+
|  1 | Анна  |  18 |
|  2 | Борис |  18 |
+----+-------+-----+
OK  SELECT  ·  строк: 2  ·  SeqScan  ·  страниц: 1  ·  0.000 c

minidb> .tables
Таблицы (1):
  users  ·  колонок 3  ·  строк 2

minidb> .quit
```

Данные лежат в `data\demo.mdb` и остаются на месте после повторного запуска.
Команды REPL: `.help`, `.history`, `.read <файл>`, `.tables`, `.schema [таблица]`,
`.quit` / `.exit`. `Ctrl+C` очищает текущий ввод и не завершает программу.

### Скрипт этапа 3: создать, вставить, прочитать

```bat
del data\stage3.mdb
build-mingw\minidb.exe --no-color data\stage3.mdb -f tests\sql\stage3_demo.sql
```

```
OK  CREATE TABLE users  ·  колонок 4  ·  таблица добавлена в каталог  ·  0.003 c
OK  INSERT users  ·  строк вставлено 3  ·  0.001 c
OK  INSERT users  ·  строк вставлено 1  ·  0.000 c
+----+-------+-----+--------+
| id | name  | age | active |
+----+-------+-----+--------+
|  1 | Анна  |  30 | TRUE   |
|  2 | Борис |  41 | TRUE   |
|  3 | Вера  |  25 | TRUE   |
|  4 | Глеб  |  18 | TRUE   |
+----+-------+-----+--------+
OK  SELECT  ·  строк: 4  ·  SeqScan  ·  страниц: 1  ·  0.000 c
...
OK  SELECT  ·  1 строка  ·  SeqScan  ·  страниц: 1  ·  0.000 c
```

Повторный запуск на том же файле читает те же строки:

```bat
build-mingw\minidb.exe --no-color data\stage3.mdb -f tests\sql\stage3_reopen.sql
```

### Скрипт этапа 4: WHERE, ORDER BY, UPDATE, DELETE

```bat
del data\stage4.mdb
build-mingw\minidb.exe --no-color data\stage4.mdb -f tests\sql\stage4_demo.sql
```

```
OK  CREATE TABLE employees  ·  колонок 5  ·  таблица добавлена в каталог  ·  0.002 c
OK  INSERT employees  ·  строк вставлено 5  ·  0.000 c
+-------+--------+
| name  | salary |
+-------+--------+
| Анна  | 120000 |
| Вера  | 150000 |
| Дарья | 110000 |
+-------+--------+
OK  SELECT  ·  строк: 3  ·  SeqScan  ·  страниц: 1  ·  0.000 c
...
Limit 2 Offset 0
└─ Sort (salary DESC)
   └─ Project [name]
      └─ Filter ((salary > 100000))
         └─ SeqScan employees
OK  EXPLAIN  ·  0.000 c
```

Повторный запуск на том же файле читает изменённые данные:

```bat
build-mingw\minidb.exe --no-color data\stage4.mdb -f tests\sql\stage4_reopen.sql
```

Сессия с планом и статистикой:

```bat
build-mingw\minidb.exe --no-color data\stage4.mdb < tests\sql\stage4_repl_input.txt
```

`.explain on` показывает план перед каждым `SELECT`, `.stats` печатает число
страниц, размер пула, hit rate, время последнего запроса и его план.

### Скрипт этапа 5: индексы и IndexScan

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
...
OK  CREATE INDEX idx_orders_customer  ·  колонка customer  ·  обычный  ·  0.001 c
...
OK  DROP INDEX idx_orders_amount  ·  таблица orders  ·  0.001 c
```

Индекс `PRIMARY KEY` создаётся автоматически; `EXPLAIN` показывает `IndexScan`,
пока индекс существует, и возвращается к `SeqScan` после `DROP INDEX`.
Проверка уникальности демонстрируется отдельным скриптом с ожидаемой ошибкой:

```bat
del data\stage5_unique.mdb
build-mingw\minidb.exe --no-color data\stage5_unique.mdb -f tests\sql\stage5_unique.sql
```

```
ОШИБКА E-CONST-03: нарушение уникальности индекса "idx_codes_code": значение 200 уже существует
```

Список индексов в REPL:

```bat
build-mingw\minidb.exe --no-color data\stage5.mdb < tests\sql\stage5_repl_input.txt
```

```
Индексы (3):
  idx_orders_id  ·  orders  ·  id  ·  UNIQUE
  idx_orders_customer  ·  orders  ·  customer
  idx_orders_amount  ·  orders  ·  amount  ·  UNIQUE
```

### Скрипт этапа 6: агрегаты и JOIN

```bat
del data\stage6.mdb
build-mingw\minidb.exe --no-color data\stage6.mdb -f tests\sql\stage6_demo.sql
```

```
Project [e.name, d.name]
└─ Join departments ON ((e.dept_id = d.id))
   └─ SeqScan employees
   └─ SeqScan departments
OK  EXPLAIN  ·  0.000 c
+--------+--------+
| e.name | d.name |
+--------+--------+
| Анна   | IT     |
| Борис  | IT     |
| Вера   | Sales  |
| Глеб   | Sales  |
+--------+--------+
OK  SELECT  ·  строк: 4  ·  HashJoin  ·  страниц: 2  ·  0.000 c
...
+----------+-------------+-------------+-------------+-------------+
| COUNT(*) | SUM(salary) | AVG(salary) | MIN(salary) | MAX(salary) |
+----------+-------------+-------------+-------------+-------------+
|        5 |         750 |       187.5 |         100 |         300 |
+----------+-------------+-------------+-------------+-------------+
OK  SELECT  ·  строк: 1  ·  SeqScan  ·  страниц: 1  ·  0.000 c
```

`LEFT JOIN` дополняет отсутствующие строки `NULL`, `GROUP BY`/`HAVING`
считают агрегаты по группам, а `ORDER BY total DESC` сортирует по алиасу
агрегата. Проверка после перезапуска:

```bat
build-mingw\minidb.exe --no-color data\stage6.mdb -f tests\sql\stage6_reopen.sql
```

План и статистика в REPL:

```bat
build-mingw\minidb.exe --no-color data\stage6.mdb < tests\sql\stage6_repl_input.txt
```

### Скрипт этапа 7: транзакции и восстановление

```bat
del data\stage7.mdb data\stage7.mdb.wal
build-mingw\minidb.exe --no-color data\stage7.mdb -f tests\sql\stage7_demo.sql
```

```
OK  CREATE TABLE accounts  ·  колонок 3  ·  таблица добавлена в каталог  ·  0.003 c
OK  INSERT accounts  ·  строк вставлено 1  ·  0.001 c
...
OK  BEGIN  ·  0.001 c
OK  INSERT accounts  ·  строк вставлено 1  ·  0.001 c
OK  UPDATE accounts  ·  строк обновлено 1  ·  0.001 c
OK  COMMIT  ·  0.003 c
+----+-------+---------+
| id | owner | balance |
+----+-------+---------+
|  1 | Анна  |     150 |
|  2 | Борис |     200 |
|  3 | Вера  |     300 |
+----+-------+---------+
OK  SELECT  ·  строк: 3  ·  SeqScan  ·  страниц: 1  ·  0.000 c
...
OK  ROLLBACK  ·  0.003 c
...
OK  CHECKPOINT  ·  0.001 c
+----------+-------+
| accounts | total |
+----------+-------+
|        4 |  1150 |
+----------+-------+
```

`COMMIT` сохраняет изменения, `ROLLBACK` их отбрасывает, `CHECKPOINT` сбрасывает
страницы и очищает журнал. Проверка после перезапуска:

```bat
build-mingw\minidb.exe --no-color data\stage7.mdb -f tests\sql\stage7_reopen.sql
```

Восстановление после сбоя: скрипт `stage7_crash.sql` открывает транзакцию и вставляет
строку без `COMMIT`, а затем процесс завершается с активной транзакцией (имитация сбоя).
При повторном открытии незафиксированное изменение откатывается по WAL:

```bat
build-mingw\minidb.exe --no-color data\stage7.mdb -f tests\sql\stage7_crash.sql
build-mingw\minidb.exe --no-color data\stage7.mdb -f tests\sql\stage7_reopen.sql
```

Сессия REPL с `BEGIN`/`ROLLBACK`/`CHECKPOINT` и `.stats`:

```bat
build-mingw\minidb.exe --no-color data\stage7.mdb < tests\sql\stage7_repl_input.txt
```

### Скрипт этапа 8: блокировки и многопоточность

```bat
del data\stage8.mdb data\stage8.mdb.wal
build-mingw\minidb.exe --no-color data\stage8.mdb -f tests\sql\stage8_demo.sql
```

```
OK  CREATE TABLE accounts  ·  колонок 3  ·  таблица добавлена в каталог  ·  0.001 c
OK  INSERT accounts  ·  строк вставлено 1  ·  0.001 c
...
OK  BEGIN  ·  0.001 c
OK  INSERT accounts  ·  строк вставлено 1  ·  0.001 c
OK  UPDATE accounts  ·  строк обновлено 1  ·  0.001 c
OK  COMMIT  ·  0.003 c
...
OK  ROLLBACK  ·  0.002 c
+----------+-------+
| accounts | total |
+----------+-------+
|        3 |   650 |
+----------+-------+
```

Явная транзакция держит монопольную блокировку таблицы до `COMMIT`/`ROLLBACK`.
Статистику блокировок показывает `.stats`:

```bat
build-mingw\minidb.exe --no-color data\stage8.mdb < tests\sql\stage8_repl_input.txt
```

```
Блокировки:       выдано 2, ожиданий 0, таймаутов 0, deadlock 0
```

Многопоточные тесты (стресс, изоляция, deadlock):

```bat
build-mingw\minidb_tests.exe --filter=lock_manager
build-mingw\minidb_tests.exe --filter=database_stage8
```

### Одна команда или скрипт

```bat
build-mingw\minidb.exe --no-color -c "SELECT 1+2*3;" data\demo.mdb
```

```
+------+
| expr |
+------+
|    7 |
+------+
OK  SELECT  ·  1 строка  ·  без FROM  ·  0.000 c
```

Пример ошибки с позицией:

```
ОШИБКА E-PARSE-01: строка 1, позиция 14: ожидалось имя таблицы после FROM, получено ';'
  SELECT * FROM;
               ^
```

## Тесты

```bat
scripts\test.bat
```

или:

```bat
ctest --test-dir build-mingw --output-on-failure
```

Фильтр по имени теста:

```bat
build-mingw\minidb_tests.exe --filter=value
build-mingw\minidb_tests.exe --filter=storage
build-mingw\minidb_tests.exe --filter=database
build-mingw\minidb_tests.exe --filter=database_stage4
build-mingw\minidb_tests.exe --filter=database_stage5
build-mingw\minidb_tests.exe --filter=database_stage6
build-mingw\minidb_tests.exe --filter=database_stage7
build-mingw\minidb_tests.exe --filter=database_stage8
build-mingw\minidb_tests.exe --filter=wal
build-mingw\minidb_tests.exe --filter=transaction_manager
build-mingw\minidb_tests.exe --filter=lock_manager
build-mingw\minidb_tests.exe --filter=bplus_tree
build-mingw\minidb_tests.exe --filter=expression_evaluator
build-mingw\minidb_tests.exe --list
```

Приёмочный тест этапа 3 вставляет 100 000 строк, закрывает файл, открывает его
снова и проверяет `COUNT(*) = 100000`:

```bat
build-mingw\minidb_tests.exe --filter=storage_stress
```

## Структура проекта

```
include/minidb/   заголовки (common, sql, exec, catalog, storage, index, txn, recovery)
src/              реализация тех же подсистем + cli/ и main.cpp
tests/            framework.hpp, unit/, integration/, recovery/, sql/
bench/            бенчмарки
docs/             архитектура, грамматика SQL, формат хранения
scripts/          build.bat, test.bat
data/             файлы БД (не попадают в git)
```

## Документация

- [`PLAN.md`](PLAN.md) — полный план работ, требования, архитектура, этапы 0–10.
- [`CHANGELOG.md`](CHANGELOG.md) — итоги по этапам простыми словами: что сделано и как проверить.
- [`docs/storage-format.md`](docs/storage-format.md) — формат страниц, кортежей, каталога, free list и файла БД.
- [`docs/sql-grammar.md`](docs/sql-grammar.md) — грамматика поддерживаемого SQL (DDL, DML, выражения).
- [`docs/defense.md`](docs/defense.md) — краткое описание проекта и ответное слово для защиты.
- [`docs/demo.md`](docs/demo.md) — что проверить руками и как показать проект на демо.

## Коды возврата `minidb`

| Код | Значение |
|-----|----------|
| 0 | успех |
| 1 | ошибка SQL |
| 2 | ошибка файла/БД |
| 3 | ошибка аргументов командной строки |
