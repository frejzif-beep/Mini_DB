# MiniDB

Мини-СУБД на C++20: собственный формат хранения на диске, подмножество SQL,
B+Tree-индексы, агрегаты и JOIN, встроенный веб-интерфейс.

## Что уже работает

- Сборка проекта через CMake, библиотека ядра `minidb_core` и сервер `minidb.exe`.
- Модуль `common`: коды ошибок `Status`, `Result<T>`, типы `TypeId`, значения `Value`,
  преобразования типов и byte I/O.
- SQL-фронтенд: лексер, парсер рекурсивным спуском, AST для `CREATE TABLE`, `DROP TABLE`,
  `DESCRIBE`, `INSERT`, `SELECT`, `UPDATE`, `DELETE` и выражений;
  ошибки с кодом, строкой, позицией и `^`.
- Каталог таблиц: `CREATE TABLE` / `DROP TABLE` / `DESCRIBE`, проверки DDL,
  `DEFAULT`, `PRIMARY KEY`, `NOT NULL`, `UNIQUE`, `VARCHAR(n)`.
- **Storage engine:** файл `*.mdb`, страницы 4 КБ, slotted-страницы,
  `DiskManager`, буферный пул с Clock-вытеснением, `TableHeap`,
  free list и переиспользование страниц после `DROP TABLE`.
- **Персистентность:** каталог и строки сохраняются в файл и читаются после
  перезапуска процесса. `INSERT`, `UPDATE` и `DELETE` меняют данные на диске.
- **DML-исполнитель:** `WHERE` со всей SQL-логикой (`AND/OR/NOT`, сравнения,
  `IS NULL`, `LIKE`/`NOT LIKE`, `IN`/`NOT IN`, `BETWEEN`/`NOT BETWEEN`),
  `ORDER BY` по нескольким колонкам, `LIMIT/OFFSET`, `DISTINCT`, `UPDATE` и
  `DELETE`, функции `LOWER`, `UPPER`, `LENGTH`, `ABS`.
- **`Binder`:** проверка колонок и типов до выполнения запроса.
- **B+Tree-индексы:** дисковые узлы в страницах, точечный и диапазонный поиск,
  `CREATE [UNIQUE] INDEX` / `DROP INDEX`, авто-индексы для `PRIMARY KEY` и
  `UNIQUE`, проверка уникальности, обслуживание индексов при
  `INSERT`/`UPDATE`/`DELETE` и выбор `IndexScan` в планировщике.
- **Агрегация и JOIN:** `COUNT/SUM/AVG/MIN/MAX`, `GROUP BY`, `HAVING`,
  `INNER JOIN` (hash для равенства, nested loop иначе), `LEFT JOIN`, алиасы
  таблиц и `t.col`, `ORDER BY` по агрегату.
- **Веб-интерфейс:** встроенный сервер отдаёт страницу с редактором SQL из папки
  `web/` и JSON-API поверх того же движка; таблицы, схема, индексы и статистика
  видны прямо в браузере.
- Тестовый микро-фреймворк и 40 unit-тестов на `Status`, `Result`, `Value`,
  `TypeId`, лексер, парсер, схему, каталог, DDL, страницы,
  DiskManager, буферный пул, TableHeap, кодек кортежей, форматтер, `Binder`,
  вычислитель выражений, B+Tree, агрегаты, JOIN и Database.

DDL, `INSERT`/`SELECT`, `UPDATE` и `DELETE` выполняются на реальном файле.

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
| `MINIDB_WERROR` | OFF | предупреждения как ошибки |
| `MINIDB_ENABLE_SANITIZERS` | OFF | ASan/UBSan (GCC/Clang) |

## Запуск

MiniDB работает как встроенный веб-сервер: `minidb.exe` открывает файл БД и
поднимает интерфейс на `127.0.0.1`.

```bat
scripts\serve.bat
```

Скрипт использует `data\web.mdb`, создаёт файл при необходимости и печатает адрес.
Порт и файл БД можно задать:

```bat
scripts\serve.bat 9000 data\shop.mdb
```

Прямой запуск:

```bat
build-mingw\minidb.exe data\shop.mdb --port 8080
build-mingw\minidb.exe data\new.mdb --create
```

Флаги:

| Флаг | Назначение |
|------|------------|
| `-h`, `--help` | показать справку |
| `--create` | создать новый файл БД |
| `--buffer-pool-size <МБ>` | размер буферного кэша (по умолчанию 64) |
| `--port <номер>` | порт веб-интерфейса (по умолчанию 8080) |

Остановка — `Ctrl+C` в том же окне.

## Веб-интерфейс

Сервер слушает только `127.0.0.1` и обрабатывает запросы по одному (однопоточно).
Откройте в браузере `http://127.0.0.1:8080` — там редактор SQL, список таблиц и
результаты запросов.

JSON-API:

| Метод и путь | Назначение |
|--------------|------------|
| `GET /` | страница интерфейса из `web/` |
| `GET /api/tables` | список таблиц, колонок и индексов |
| `POST /api/query` | выполнить SQL: тело `{"sql": "..."}` |
| `POST /api/reset` | пересоздать файл БД |

`POST /api/query` понимает несколько инструкций за раз и возвращает результат
пакетом.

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
include/minidb/   заголовки (common, sql, exec, catalog, storage, index, server)
src/              реализация тех же подсистем + main.cpp
tests/            framework.hpp, unit/, sql/
web/              статика встроенного веб-интерфейса
scripts/          build.bat, test.bat, serve.bat
data/             файлы БД (не попадают в git)
```

## Документация

- [`PLAN.md`](PLAN.md) — полный план работ, требования, архитектура, этапы 0–6.
- [`CHANGELOG.md`](CHANGELOG.md) — итоги по этапам простыми словами: что сделано и как проверить.
- [`docs/storage-format.md`](docs/storage-format.md) — формат страниц, кортежей, каталога, free list и файла БД.
- [`docs/sql-grammar.md`](docs/sql-grammar.md) — грамматика поддерживаемого SQL (DDL, DML, выражения).
- [`docs/defense.md`](docs/defense.md) — краткое описание проекта и ответное слово для защиты.
- [`docs/demo.md`](docs/demo.md) — что проверить руками и как показать проект на демо.

## Коды возврата `minidb`

| Код | Значение |
|-----|----------|
| 0 | успех |
| 2 | ошибка файла/БД |
| 3 | ошибка аргументов командной строки |
