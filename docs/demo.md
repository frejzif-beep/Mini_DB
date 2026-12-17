# Ручная проверка и демо (этап 6)

Этап 6 — это **агрегация и JOIN**. MiniDB умеет соединять таблицы через
`INNER JOIN` (hash для равенства колонок, nested loop для остальных условий)
и `LEFT JOIN`, считать `COUNT/SUM/AVG/MIN/MAX`, группировать строки через
`GROUP BY`, фильтровать группы через `HAVING` и сортировать по агрегатам.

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

## 2. JOIN и агрегаты на реальном файле

```bat
del data\stage6.mdb
build-mingw\minidb.exe --no-color data\stage6.mdb -f tests\sql\stage6_demo.sql
```

```
OK  CREATE TABLE departments  ·  колонок 2  ·  таблица добавлена в каталог  ·  0.003 c
OK  CREATE TABLE employees  ·  колонок 4  ·  таблица добавлена в каталог  ·  0.003 c
OK  INSERT departments  ·  строк вставлено 3  ·  0.001 c
OK  INSERT employees  ·  строк вставлено 5  ·  0.001 c
+--------+--------+
| e.name | d.name |
+--------+--------+
| Анна   | IT     |
| Борис  | IT     |
| Вера   | Sales  |
| Глеб   | Sales  |
+--------+--------+
OK  SELECT  ·  строк: 4  ·  HashJoin  ·  страниц: 2  ·  0.000 c
+--------+--------+
| d.name | e.name |
+--------+--------+
| IT     | Анна   |
| IT     | Борис  |
| Sales  | Вера   |
| Sales  | Глеб   |
| HR     | NULL   |
+--------+--------+
OK  SELECT  ·  строк: 5  ·  HashJoin  ·  страниц: 2  ·  0.000 c
+----------+-------------+-------------+-------------+-------------+
| COUNT(*) | SUM(salary) | AVG(salary) | MIN(salary) | MAX(salary) |
+----------+-------------+-------------+-------------+-------------+
|        5 |         750 |       187.5 |         100 |         300 |
+----------+-------------+-------------+-------------+-------------+
OK  SELECT  ·  строк: 1  ·  SeqScan  ·  страниц: 1  ·  0.000 c
+--------+-----+-------+
| d.name | cnt | total |
+--------+-----+-------+
| IT     |   2 |   300 |
| Sales  |   2 |   150 |
+--------+-----+-------+
OK  SELECT  ·  строк: 2  ·  HashJoin  ·  страниц: 2  ·  0.000 c
```

**Что сказать:** «`INNER JOIN` соединил сотрудников с отделами, `LEFT JOIN`
добавил отдел HR без сотрудников с `NULL`. `SUM/AVG/MIN/MAX` пропустили `NULL`
в зарплате Глеба. `GROUP BY` с `HAVING` оставил отделы, где хотя бы два
сотрудника, а `ORDER BY total DESC` отсортировал по алиасу агрегата».

---

## 3. Главное: данные и запросы переживают перезапуск

Процесс уже завершился. Запускаем **новый** процесс на том же файле:

```bat
build-mingw\minidb.exe --no-color data\stage6.mdb -f tests\sql\stage6_reopen.sql
```

```
+----------+-------------+-------------+
| COUNT(*) | SUM(salary) | AVG(salary) |
+----------+-------------+-------------+
|        5 |         750 |       187.5 |
+----------+-------------+-------------+
OK  SELECT  ·  строк: 1  ·  SeqScan  ·  страниц: 1  ·  0.001 c
+--------+----------+
| d.name | COUNT(*) |
+--------+----------+
| IT     |        2 |
| Sales  |        2 |
+--------+----------+
OK  SELECT  ·  строк: 2  ·  HashJoin  ·  страниц: 2  ·  0.000 c
```

**Что сказать:** «Это новый процесс. Он прочитал каталог и страницы с диска,
снова выполнил JOIN и агрегаты — данные не потерялись».

---

## 4. Статистика в REPL

```bat
build-mingw\minidb.exe --no-color data\stage6.mdb < tests\sql\stage6_repl_input.txt
```

```
+--------+-----+
| d.name | cnt |
+--------+-----+
| IT     |   2 |
| Sales  |   2 |
+--------+-----+
OK  SELECT  ·  строк: 2  ·  HashJoin  ·  страниц: 2  ·  0.000 c
БД:               data\stage6.mdb  (6 страниц)
Буферный пул:     16384 стр., в кэше 3, грязных 0, hit rate 40.0%
Последний запрос: 0.000 c, страниц 2, строк 2
План:             SELECT  ·  строк: 2  ·  HashJoin  ·  страниц: 2
```

**Что сказать:** «`.stats` подтверждает, что JOIN прочитал две страницы,
а запрос вернул две группы».

---

## 5. Все тесты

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
Итого: 40 пройдено, 0 провалено (3573 ms)
```

**Что сказать:** «40 тестов на модули и сквозные сценарии: JOIN, `GROUP BY`/
`HAVING`, `LEFT JOIN` с `NULL`, глобальные агрегаты, индексы, DML и перезапуск».

---

## 6. Приёмка этапа: 100 000 строк и перезапуск

```bat
build-mingw\minidb_tests.exe --filter=storage_stress
```

```
[ RUN      ] storage_stress.insert_100k_and_reopen
[       OK ] storage_stress.insert_100k_and_reopen (2632 ms)
Итого: 1 пройдено, 0 провалено, 39 пропущено (2632 ms)
```

Тест вставляет 100 000 строк, закрывает файл, открывает его снова и проверяет
`COUNT(*) = 100000`. В Release-сборке это занимает около 2.6 секунды.

Дополнительно можно показать тесты этапа 6:

```bat
build-mingw\minidb_tests.exe --filter=database_stage6
build-mingw\minidb_tests.exe --filter=parser_stage6
```

---

## 7. Строгая Release-сборка

```bat
cmake -S . -B build-werror-stage6 -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DMINIDB_WERROR=ON
cmake --build build-werror-stage6 -j
build-werror-stage6\minidb_tests.exe
```

Ожидаемо: сборка без предупреждений и `40 пройдено, 0 провалено`.

**Что сказать:** «Флаг `MINIDB_WERROR=ON` превращает любое предупреждение
компилятора в ошибку. Release-сборка проходит — код чистый».

---

## 8. Порядок демонстрации на 3 минуты

1. `--version` — 5 секунд: программа собирается и запускается.
2. `-f tests\sql\stage6_demo.sql` — 50 секунд: JOIN, LEFT JOIN, агрегаты,
   `GROUP BY`/`HAVING`.
3. `-f tests\sql\stage6_reopen.sql` — 20 секунд: **новый процесс** снова
   считает JOIN и агрегаты.
4. `data\stage6.mdb < tests\sql\stage6_repl_input.txt` — 25 секунд: `.stats`.
5. `--filter=storage_stress` — 10 секунд: 100 000 строк и перезапуск.
6. `scripts\test.bat` — 30 секунд: 40 тестов, все зелёные.
7. Показать `CHANGELOG.md`, `docs/sql-grammar.md`, `docs/storage-format.md` —
   30 секунд.

Итого около 2–3 минут без спешки.

---

## 9. Чего сейчас нет (чтобы не обещать лишнего)

- Нет `RIGHT JOIN`/`FULL JOIN`, `UNION` и `COUNT(DISTINCT ...)`.
- Нет cost-based оптимизатора и выбора порядка join по статистике.
- Нет транзакций и WAL: `BEGIN/COMMIT/ROLLBACK` и восстановление после `kill`
  не реализованы. При штатном закрытии данные и индексы сохраняются.
- Подзапросы, `CAST` и `DATE/TIMESTAMP` пока не поддерживаются.
