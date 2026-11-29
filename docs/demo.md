# Ручная проверка и демо (этап 4)

Этап 4 — это **полноценный DML-исполнитель**. MiniDB умеет выбирать нужные
строки (`WHERE` со всей SQL-логикой), сортировать (`ORDER BY`), брать срез
(`LIMIT/OFFSET`), убирать дубликаты (`DISTINCT`), а также менять (`UPDATE`)
и удалять (`DELETE`) данные. План запроса показывает `EXPLAIN`, статистику —
`.stats`. Все изменения сохраняются в файле `*.mdb`.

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

## 2. DML на реальном файле: WHERE, ORDER BY, UPDATE, DELETE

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
OK  UPDATE employees  ·  строк обновлено 1  ·  0.000 c
OK  UPDATE employees  ·  строк обновлено 5  ·  0.000 c
OK  DELETE employees  ·  строк удалено 1  ·  0.000 c
+----+-------+--------+
| id | name  | salary |
+----+-------+--------+
|  1 | Анна  | 130000 |
|  3 | Вера  | 150000 |
|  4 | Глеб  | NULL   |
|  5 | Дарья | 110000 |
+----+-------+--------+
OK  SELECT  ·  строк: 4  ·  SeqScan  ·  страниц: 1  ·  0.000 c
Limit 2 Offset 0
└─ Sort (salary DESC)
   └─ Project [name]
      └─ Filter ((salary > 100000))
         └─ SeqScan employees
OK  EXPLAIN  ·  0.000 c
+----------+
| COUNT(*) |
+----------+
|        4 |
+----------+
OK  SELECT  ·  строк: 1  ·  SeqScan  ·  страниц: 1  ·  0.000 c
```

**Что сказать:** «`WHERE` оставил только нужные строки, `ORDER BY ... LIMIT`
взял три самых высоких зарплаты, `DISTINCT` убрал повторяющиеся города,
`LIKE` нашёл имена на «а», `IN` и `BETWEEN` отработали диапазоны. `UPDATE`
поднял зарплату Анне, а второй `UPDATE` без `WHERE` деактивировал всех.
`DELETE` удалил Бориса с зарплатой ниже 100000. `EXPLAIN` показывает план:
`Limit → Sort → Project → Filter → SeqScan`».

---

## 3. Главное: изменения переживают перезапуск

Процесс уже завершился. Запускаем **новый** процесс на том же файле:

```bat
build-mingw\minidb.exe --no-color data\stage4.mdb -f tests\sql\stage4_reopen.sql
```

```
+----+-------+--------+
| id | name  | salary |
+----+-------+--------+
|  1 | Анна  | 130000 |
|  3 | Вера  | 150000 |
|  4 | Глеб  | NULL   |
|  5 | Дарья | 110000 |
+----+-------+--------+
OK  SELECT  ·  строк: 4  ·  SeqScan  ·  страниц: 1  ·  0.000 c
+----------+
| COUNT(*) |
+----------+
|        4 |
+----------+
OK  SELECT  ·  строк: 1  ·  SeqScan  ·  страниц: 1  ·  0.000 c
```

**Что сказать:** «Это новый процесс. Он прочитал каталог из системных страниц,
нашёл страницы таблицы и увидел уже изменённые и удалённые строки. Данные
не потерялись».

---

## 4. План и статистика в REPL

```bat
build-mingw\minidb.exe --no-color data\stage4.mdb < tests\sql\stage4_repl_input.txt
```

```
Показ плана: включён
Sort (salary DESC)
└─ Project [name, salary]
   └─ Filter ((salary >= 100000))
      └─ SeqScan employees
+-------+--------+
| name  | salary |
+-------+--------+
| Вера  | 150000 |
| Анна  | 130000 |
| Дарья | 110000 |
+-------+--------+
OK  SELECT  ·  строк: 3  ·  SeqScan  ·  страниц: 1  ·  0.001 c
БД:               data\stage4.mdb  (3 страниц)
Буферный пул:     16384 стр., в кэше 2, грязных 0, hit rate 33.3%
Последний запрос: 0.000 c, страниц 1, строк 3
План:             SELECT  ·  строк: 3  ·  SeqScan  ·  страниц: 1
Sort (city ASC)
└─ Distinct
   └─ Project [city]
      └─ SeqScan employees
+--------+
| city   |
+--------+
| Казань |
| Москва |
| Омск   |
+--------+
OK  SELECT  ·  строк: 3  ·  SeqScan  ·  страниц: 1  ·  0.000 c
Показ плана: выключен
```

**Что сказать:** «`.explain on` включает показ плана перед каждым `SELECT`.
`.stats` печатает число страниц, размер пула, hit rate, время последнего
запроса и его план. `.explain off` выключает автопоказ».

---

## 5. Каталог: `.tables` и `.schema`

```bat
build-mingw\minidb.exe --no-color data\stage4.mdb
```

```
MiniDB 0.1.0 · storage engine · Debug
БД: data\stage4.mdb · страниц: 3 · буферный пул: 16384 стр.
Подсказка: .help — команды, .quit — выход

minidb> .tables
Таблицы (1):
  employees  ·  колонок 5  ·  строк 4

minidb> .schema employees
CREATE TABLE employees (
    id      INT          PRIMARY KEY,
    name    VARCHAR(50)  NOT NULL,
    city    VARCHAR(50),
    salary  INT,
    active  BOOL         DEFAULT TRUE
);

minidb> .quit
```

**Что сказать:** «`.tables` показывает число колонок и живых строк,
`.schema` печатает DDL. Схема загружена из файла, а не введена заново».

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
Итого: 214 пройдено, 0 провалено (3235 ms)
```

**Что сказать:** «214 тестов: 174 с этапов 0–3 и 40 новых. Новые проверяют
парсер DML, вычислитель выражений, `Binder` и сквозные сценарии Database:
`WHERE`, `ORDER BY`, `LIMIT/OFFSET`, `DISTINCT`, `UPDATE`, `DELETE`, `EXPLAIN`,
`.stats` и переиспользование страниц».

---

## 7. Приёмка этапа: 100 000 строк и перезапуск

```bat
build-mingw\minidb_tests.exe --filter=storage_stress
```

```
[ RUN      ] storage_stress.insert_100k_and_reopen
[       OK ] storage_stress.insert_100k_and_reopen (2372 ms)
Итого: 1 пройдено, 0 провалено, 213 пропущено (2372 ms)
```

Тест вставляет 100 000 строк, закрывает файл, открывает его снова и проверяет
`COUNT(*) = 100000`. В Release-сборке это занимает около 0.23 секунды.

Дополнительно можно показать тесты этапа 4:

```bat
build-mingw\minidb_tests.exe --filter=database_stage4
build-mingw\minidb_tests.exe --filter=expression_evaluator
build-mingw\minidb_tests.exe --filter=binder
build-mingw\minidb_tests.exe --filter=parser_stage4
```

---

## 8. Строгая Release-сборка

```bat
cmake -S . -B build-werror-stage4 -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DMINIDB_WERROR=ON
cmake --build build-werror-stage4 -j
build-werror-stage4\minidb_tests.exe
```

Ожидаемо: сборка без предупреждений и `214 пройдено, 0 провалено`.

**Что сказать:** «Флаг `MINIDB_WERROR=ON` превращает любое предупреждение
компилятора в ошибку. Release-сборка проходит — код чистый».

---

## 9. Порядок демонстрации на 3 минуты

1. `--version` — 5 секунд: программа собирается и запускается.
2. `-f tests\sql\stage4_demo.sql` — 50 секунд: `WHERE`, `ORDER BY`, `LIMIT`,
   `DISTINCT`, `LIKE`, `IN`, `BETWEEN`, `UPDATE`, `DELETE`, `EXPLAIN`.
3. `-f tests\sql\stage4_reopen.sql` — 20 секунд: **новый процесс** видит
   изменения и удаления.
4. `data\stage4.mdb < tests\sql\stage4_repl_input.txt` — 25 секунд:
   `.explain on`, `.stats`, `.explain off`.
5. `--filter=storage_stress` — 10 секунд: 100 000 строк и перезапуск.
6. `scripts\test.bat` — 30 секунд: 214 тестов, все зелёные.
7. Показать `CHANGELOG.md`, `docs/sql-grammar.md`, `docs/storage-format.md` —
   30 секунд.

Итого около 2–3 минут без спешки.

---

## 10. Чего сейчас нет (чтобы не обещать лишнего)

- Нет `JOIN`, `GROUP BY`, `HAVING`, `SUM/AVG/MIN/MAX` — это этап 6.
- Нет индексов: любой `SELECT` — полное сканирование (этап 5).
- Нет транзакций и WAL: `BEGIN/COMMIT/ROLLBACK` и восстановление после `kill` —
  этап 7. При штатном закрытии данные сохраняются.
- Внешняя сортировка не реализована: большие результаты сортируются в памяти.
- Подзапросы, `CAST` и `DATE/TIMESTAMP` пока не поддерживаются.
