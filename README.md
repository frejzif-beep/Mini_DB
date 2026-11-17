# MiniDB

Мини-СУБД на C++20: собственный формат хранения на диске, подмножество SQL,
B+Tree-индексы, транзакции с WAL и восстановлением после сбоя, консольный REPL.

**Этап 0 завершён. Следующий этап — 1 (SQL-фронтенд и REPL).**

## Что уже работает

- Сборка проекта через CMake, библиотека ядра `minidb_core` и клиент `minidb.exe`.
- Модуль `common`: коды ошибок `Status`, `Result<T>`, типы `TypeId`, значения `Value`,
  потокобезопасный логгер с уровнями.
- Тестовый микро-фреймворк и unit-тесты на `Status`, `Result`, `Value`, `TypeId`, логирование.
- CLI-каркас: `--help`, `--version`, разбор флагов, коды возврата.

Движок БД (страницы, каталог, SQL) появится на этапах 1–7 согласно плану.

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
- `docs/` — появится на этапах 1–10 (архитектура, грамматика, формат хранения).

## Коды возврата `minidb`

| Код | Значение |
|-----|----------|
| 0 | успех |
| 1 | ошибка SQL |
| 2 | ошибка файла/БД |
| 3 | ошибка аргументов командной строки |
