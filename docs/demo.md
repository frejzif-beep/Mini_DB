# Ручная проверка и демо (этап 8)

Этап 8 — это **блокировки и многопользовательский режим**. MiniDB поддерживает
`LockManager` с блокировками ресурсов shared/exclusive, очередью ожидания,
таймаутом (`E-TXN-03`) и обнаружением взаимных блокировок (`E-TXN-04`). Явная
транзакция держит блокировки таблиц до `COMMIT`/`ROLLBACK`; автозафиксированные
инструкции безопасны при параллельных потоках. `.stats` показывает счётчики
блокировок. Транзакции и WAL (этап 7) тоже работают — см. раздел 4.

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

## 4. Транзакции и восстановление после сбоя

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
```

**Что сказать:** «`COMMIT` сохранил транзакцию, `ROLLBACK` отбросил
незафиксированные изменения, `CHECKPOINT` сбросил страницы и очистил журнал».

Теперь имитируем сбой: скрипт `stage7_crash.sql` открывает транзакцию и
вставляет строку без `COMMIT`, после чего процесс завершается:

```bat
build-mingw\minidb.exe --no-color data\stage7.mdb -f tests\sql\stage7_crash.sql
build-mingw\minidb.exe --no-color data\stage7.mdb -f tests\sql\stage7_reopen.sql
```

```
+----+-------+---------+
| id | owner | balance |
+----+-------+---------+
|  1 | Анна  |     150 |
|  2 | Борис |     200 |
|  3 | Вера  |     300 |
|  5 | Дина  |     500 |
+----+-------+---------+
OK  SELECT  ·  строк: 4  ·  SeqScan  ·  страниц: 1  ·  0.000 c
```

**Что сказать:** «После сбоя строка «Призрак» и незафиксированное изменение
баланса исчезли: при открытии БД журнал WAL откатил незафиксированную
транзакцию. Зафиксированные данные остались на месте».

Блокировки и многопоточность (этап 8):

```bat
del data\stage8.mdb data\stage8.mdb.wal
build-mingw\minidb.exe --no-color data\stage8.mdb -f tests\sql\stage8_demo.sql
build-mingw\minidb.exe --no-color data\stage8.mdb < tests\sql\stage8_repl_input.txt
build-mingw\minidb_tests.exe --filter=lock_manager
```

`.stats` печатает `Блокировки: выдано 2, ожиданий 0, таймаутов 0, deadlock 0`,
а тест `lock_manager.deadlock_detected` показывает обнаружение взаимной блокировки.

**Что сказать:** «Транзакция держит монопольную блокировку таблицы до COMMIT,
поэтому другие потоки не видят незафиксированных данных; взаимные блокировки
распознаются и не приводят к зависанию».

---

## 5. План и статистика в REPL

```bat
build-mingw\minidb.exe --no-color data\stage6.mdb < tests\sql\stage6_repl_input.txt
```

```
GroupBy [d.name]
└─ Having ((COUNT(*) > 1))
   └─ Project [d.name, COUNT(*)]
      └─ Join departments ON ((e.dept_id = d.id))
         └─ SeqScan employees
         └─ SeqScan departments
OK  EXPLAIN  ·  0.000 c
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

**Что сказать:** «`EXPLAIN` показывает порядок шагов: `GroupBy → Having →
Project → Join → SeqScan`. `.stats` подтверждает, что JOIN прочитал две
страницы».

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
Итого: 261 пройдено, 0 провалено (57614 ms)
```

**Что сказать:** «261 тест: 249 с этапов 0–7 и 12 новых. Новые проверяют
менеджер блокировок (совместимость, таймаут, апгрейд, deadlock) и
многопоточность базы (стресс, изоляция незафиксированной транзакции)».

---

## 7. Приёмка этапа: 100 000 строк и перезапуск

```bat
build-mingw\minidb_tests.exe --filter=storage_stress
```

```
[ RUN      ] storage_stress.insert_100k_and_reopen
[       OK ] storage_stress.insert_100k_and_reopen (2632 ms)
Итого: 1 пройдено, 0 провалено, 260 пропущено (2632 ms)
```

Тест вставляет 100 000 строк, закрывает файл, открывает его снова и проверяет
`COUNT(*) = 100000`. В Release-сборке это занимает около 2.6 секунды.

Дополнительно можно показать тесты этапа 7 и 8:

```bat
build-mingw\minidb_tests.exe --filter=database_stage7
build-mingw\minidb_tests.exe --filter=wal
build-mingw\minidb_tests.exe --filter=transaction_manager
build-mingw\minidb_tests.exe --filter=database_stage8
build-mingw\minidb_tests.exe --filter=lock_manager
```

---

## 8. Строгая Release-сборка

```bat
cmake -S . -B build-werror-stage8 -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DMINIDB_WERROR=ON
cmake --build build-werror-stage8 -j
build-werror-stage8\minidb_tests.exe
```

Ожидаемо: сборка без предупреждений и `261 пройдено, 0 провалено`.

**Что сказать:** «Флаг `MINIDB_WERROR=ON` превращает любое предупреждение
компилятора в ошибку. Release-сборка проходит — код чистый».

---

## 9. Порядок демонстрации на 3 минуты

1. `--version` — 5 секунд: программа собирается и запускается.
2. `-f tests\sql\stage8_demo.sql` — 30 секунд: транзакции `BEGIN`/`COMMIT`/`ROLLBACK`.
3. `data\stage8.mdb < tests\sql\stage8_repl_input.txt` — 20 секунд: `.stats`
   со счётчиками блокировок.
4. `--filter=lock_manager` — 10 секунд: таймаут и обнаружение deadlock.
5. `--filter=database_stage8` — 10 секунд: стресс из потоков и изоляция.
6. `-f tests\sql\stage7_demo.sql` — 30 секунд: транзакции и WAL.
7. `--filter=storage_stress` — 10 секунд: 100 000 строк и перезапуск.
8. `scripts\test.bat` — 30 секунд: 261 тест, все зелёные.
9. Показать `CHANGELOG.md`, `docs/sql-grammar.md`, `docs/defense.md` — 30 секунд.

Итого около 3 минут без спешки.

---

## 10. Чего сейчас нет (чтобы не обещать лишнего)

- Нет `RIGHT JOIN`/`FULL JOIN`, `UNION` и `COUNT(DISTINCT ...)`.
- Нет cost-based оптимизатора и выбора порядка join по статистике.
- Нет нескольких соединений: одна явная транзакция за раз; параллельно
  безопасны автозафиксированные инструкции. Нет TCP-сервера и `SAVEPOINT`.
- Подзапросы, `CAST` и `DATE/TIMESTAMP` пока не поддерживаются.
- WAL пишется одним файлом и полностью очищается на `CHECKPOINT`/восстановлении;
  LSN в заголовке страницы и инкрементальный redo — возможное развитие.
