# MiniDB

Мини-СУБД на C++20: собственный формат хранения на диске, подмножество SQL,
B+Tree-индексы, транзакции с WAL и восстановлением после сбоя, консольный REPL.

**Этап 2 завершён. Следующий этап — 3 (storage engine и персистентность).**

## Что уже работает

- Сборка проекта через CMake, библиотека ядра `minidb_core` и клиент `minidb.exe`.
- Модуль `common`: коды ошибок `Status`, `Result<T>`, типы `TypeId`, значения `Value`,
  потокобезопасный логгер с уровнями, преобразования типов.
- SQL-фронтенд: лексер, парсер рекурсивным спуском, AST для `CREATE TABLE`, `DROP TABLE`,
  `DESCRIBE`, `INSERT`, `SELECT` и выражений; ошибки с кодом, строкой, позицией и `^`.
- Каталог таблиц в памяти: `CREATE TABLE` / `DROP TABLE` / `DESCRIBE`, проверки DDL,
  `DEFAULT`, `PRIMARY KEY`, `NOT NULL`, `UNIQUE`, `VARCHAR(n)`.
- Интерактивный REPL: `minidb>` / `minidb->`, многострочный ввод, история,
  `.help`, `.history`, `.read`, `.tables`, `.schema`, `.quit`; режимы `-c` и `-f`.
- Тестовый микро-фреймворк и 134 unit-теста на `Status`, `Result`, `Value`, `TypeId`,
  логирование, лексер, парсер, схему, каталог и DDL.

DDL уже выполняется (таблицы видны в каталоге до выхода из процесса). `INSERT` и `SELECT`
пока только разбираются: хранение — этап 3, фильтры и сортировка — этап 4.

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
minidb->     name VARCHAR(50) NOT NULL
minidb-> );
OK  CREATE TABLE users  ·  колонок 2  ·  таблица добавлена в каталог  ·  0.000 c

minidb> .tables
Таблицы (1):
  users  ·  колонок 2

minidb> .schema users
CREATE TABLE users (
    id    INT          PRIMARY KEY,
    name  VARCHAR(50)  NOT NULL
);
```

Команды REPL: `.help`, `.history`, `.read <файл>`, `.tables`, `.schema [таблица]`,
`.quit` / `.exit`. `Ctrl+C` очищает текущий ввод и не завершает программу.

### DDL-скрипт

```bat
build-mingw\minidb.exe --no-color data\demo.mdb -f tests\sql\stage2_demo.sql
```

```
OK  CREATE TABLE users  ·  колонок 3  ·  таблица добавлена в каталог  ·  0.000 c
CREATE TABLE users (
    id    INT          PRIMARY KEY,
    name  VARCHAR(50)  NOT NULL,
    age   INT          DEFAULT 18
);
OK  DESCRIBE users  ·  колонок 3  ·  0.000 c
...
OK  DROP TABLE orders  ·  колонок 3  ·  таблица удалена из каталога  ·  0.000 c
```

### Одна команда или скрипт

```bat
build-mingw\minidb.exe --no-color -c "SELECT 1+2*3;" data\demo.mdb
build-mingw\minidb.exe --no-color data\demo.mdb -f tests\sql\stage1_demo.sql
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
build-mingw\minidb_tests.exe --filter=catalog
build-mingw\minidb_tests.exe --list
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
- [`docs/defense.md`](docs/defense.md) — краткое описание проекта и ответное слово для защиты.
- [`docs/demo.md`](docs/demo.md) — что проверить руками и как показать проект на демо.
- `docs/` — архитектура, грамматика SQL и формат хранения появятся на этапах 3–10.

## Коды возврата `minidb`

| Код | Значение |
|-----|----------|
| 0 | успех |
| 1 | ошибка SQL |
| 2 | ошибка файла/БД |
| 3 | ошибка аргументов командной строки |
