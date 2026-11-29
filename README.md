# MiniDB

Мини-СУБД на C++20: собственный формат хранения на диске, подмножество SQL,
B+Tree-индексы, транзакции с WAL и восстановлением после сбоя, консольный REPL.

**Этап 3 завершён. Следующий этап — 4 (полноценный DML-исполнитель).**

## Что уже работает

- Сборка проекта через CMake, библиотека ядра `minidb_core` и клиент `minidb.exe`.
- Модуль `common`: коды ошибок `Status`, `Result<T>`, типы `TypeId`, значения `Value`,
  потокобезопасный логгер с уровнями, преобразования типов, byte I/O и CRC32.
- SQL-фронтенд: лексер, парсер рекурсивным спуском, AST для `CREATE TABLE`, `DROP TABLE`,
  `DESCRIBE`, `INSERT`, `SELECT` и выражений; ошибки с кодом, строкой, позицией и `^`.
- Каталог таблиц: `CREATE TABLE` / `DROP TABLE` / `DESCRIBE`, проверки DDL,
  `DEFAULT`, `PRIMARY KEY`, `NOT NULL`, `UNIQUE`, `VARCHAR(n)`.
- **Storage engine:** файл `*.mdb`, страницы 4 КБ, slotted-страницы, CRC32,
  `DiskManager`, буферный пул с Clock-вытеснением, `TableHeap`, `FreeSpaceMap`.
- **Персистентность:** каталог и строки сохраняются в файл и читаются после
  перезапуска процесса. `INSERT` реально пишет данные, `SELECT * FROM t` и
  `SELECT COUNT(*) FROM t` читают их обратно.
- Интерактивный REPL: `minidb>` / `minidb->`, многострочный ввод, история,
  `.help`, `.history`, `.read`, `.tables` (с числом строк), `.schema`, `.quit`;
  режимы `-c` и `-f`.
- Тестовый микро-фреймворк и 174 unit-теста на `Status`, `Result`, `Value`, `TypeId`,
  логирование, лексер, парсер, схему, каталог, DDL, страницы, DiskManager,
  буферный пул, TableHeap, кодек кортежей, форматтер и Database.

DDL и `INSERT`/`SELECT` уже выполняются на реальном файле. `WHERE`, `ORDER BY`,
`UPDATE` и `DELETE` — этап 4, индексы — этап 5, транзакции и WAL — этап 7.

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
- [`docs/storage-format.md`](docs/storage-format.md) — формат страниц, кортежей, каталога и файла БД.
- [`docs/defense.md`](docs/defense.md) — краткое описание проекта и ответное слово для защиты.
- [`docs/demo.md`](docs/demo.md) — что проверить руками и как показать проект на демо.
- `docs/` — архитектура и грамматика SQL появятся на этапах 4–10.

## Коды возврата `minidb`

| Код | Значение |
|-----|----------|
| 0 | успех |
| 1 | ошибка SQL |
| 2 | ошибка файла/БД |
| 3 | ошибка аргументов командной строки |
