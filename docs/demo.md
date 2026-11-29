# Ручная проверка и демо (этап 2)

Этап 2 — это каталог таблиц и DDL. `CREATE TABLE` теперь **реально создаёт** таблицу
в каталоге, `DROP TABLE` удаляет её, `DESCRIBE`, `.tables` и `.schema` показывают схемы.
Каталог живёт **в памяти сессии**: после выхода таблицы исчезают. `INSERT` и `SELECT`
пока разбираются, но не исполняются — хранение в файле начинается на этапе 3.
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

**Что сказать:** «Программа собирается и знает свою версию, компилятор и стандарт языка».

---

## 2. DDL-скрипт: создать, показать, удалить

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
OK  CREATE TABLE orders  ·  колонок 3  ·  таблица добавлена в каталог  ·  0.000 c
CREATE TABLE orders (
    id       INT     PRIMARY KEY,
    user_id  INT     NOT NULL,
    amount   DOUBLE  DEFAULT 0
);
OK  DESCRIBE orders  ·  колонок 3  ·  0.000 c
OK  DROP TABLE orders  ·  колонок 3  ·  таблица удалена из каталога  ·  0.000 c
```

**Что сказать:** «`CREATE TABLE` не просто разбирается — таблица появляется в каталоге.
`DESCRIBE` печатает её схему, `DROP TABLE` удаляет. Видно, что `PRIMARY KEY`, `NOT NULL`
и `DEFAULT` сохранились в схеме».

---

## 3. Сессия: `.tables`, `.schema`, ошибки

```bat
build-mingw\minidb.exe --no-color data\demo.mdb < tests\sql\stage2_repl_input.txt
```

```
OK  CREATE TABLE users  ·  колонок 3  ·  таблица добавлена в каталог  ·  0.000 c
OK  CREATE TABLE orders  ·  колонок 3  ·  таблица добавлена в каталог  ·  0.000 c
Таблицы (2):
  orders  ·  колонок 3
  users  ·  колонок 3
CREATE TABLE users (
    id    INT          PRIMARY KEY,
    name  VARCHAR(50)  NOT NULL,
    age   INT          DEFAULT 18
);
CREATE TABLE orders (
    id       INT     PRIMARY KEY,
    user_id  INT     NOT NULL,
    amount   DOUBLE
);
CREATE TABLE users (
    id    INT          PRIMARY KEY,
    name  VARCHAR(50)  NOT NULL,
    age   INT          DEFAULT 18
);
CREATE TABLE orders (
    id       INT     PRIMARY KEY,
    user_id  INT     NOT NULL,
    amount   DOUBLE
);
OK  DESCRIBE orders  ·  колонок 3  ·  0.000 c
OK  DROP TABLE orders  ·  колонок 3  ·  таблица удалена из каталога  ·  0.000 c
Таблицы (1):
  users  ·  колонок 3
ОШИБКА E-TABLE-02: таблица "USERS" уже существует
ОШИБКА E-TABLE-01: таблица "missing" не найдена
```

Порядок строк `stdout` и `stderr` в консоли может отличаться — это разные потоки.
Главное: после `DROP TABLE orders` в `.tables` осталась одна таблица; повторное
создание `USERS` дало `E-TABLE-02`, а `DESCRIBE missing` — `E-TABLE-01`.

**Что сказать:** «Имена таблиц сравниваются без учёта регистра, поэтому `USERS` —
дубликат `users`. Ошибки имеют стабильные коды, а не просто текст».

---

## 4. Интерактивная консоль

```bat
build-mingw\minidb.exe --no-color data\demo.mdb
```

```
MiniDB 0.1.0 · SQL-фронтенд и REPL · Debug
БД: data\demo.mdb · каталог в памяти (хранение — этап 3)
Подсказка: .help — команды, .quit — выход

minidb>
```

Ввести:

```
CREATE TABLE users (
    id INT PRIMARY KEY,
    name VARCHAR(50) NOT NULL
);
```

После первой строки приглашение меняется на `minidb->`, после `);` печатается:

```
OK  CREATE TABLE users  ·  колонок 2  ·  таблица добавлена в каталог  ·  0.000 c
```

Затем:

```
minidb> .tables
Таблицы (1):
  users  ·  колонок 2

minidb> .schema users
CREATE TABLE users (
    id    INT          PRIMARY KEY,
    name  VARCHAR(50)  NOT NULL
);

minidb> DESCRIBE users;
CREATE TABLE users (
    id    INT          PRIMARY KEY,
    name  VARCHAR(50)  NOT NULL
);
OK  DESCRIBE users  ·  колонок 2  ·  0.000 c

minidb> .history
minidb> .quit
```

**Что сказать:** «REPL накапливает ввод до `;`, каталог доступен через `.tables`
и `.schema`, а `DESCRIBE` делает то же самое обычной SQL-командой».

---

## 5. Ошибка отсутствующей таблицы и код возврата

```bat
build-mingw\minidb.exe --no-color -c "DESCRIBE missing;" data\demo.mdb
echo %errorlevel%
```

```
ОШИБКА E-TABLE-01: таблица "missing" не найдена
1
```

Ошибка разбора по-прежнему показывает позицию:

```bat
build-mingw\minidb.exe --no-color -c "SELECT * FROM;" data\demo.mdb
```

```
ОШИБКА E-PARSE-01: строка 1, позиция 14: ожидалось имя таблицы после FROM, получено ';'
  SELECT * FROM;
               ^
```

**Что сказать:** «Ошибки DDL и ошибки разбора — разные коды, но обе содержат понятное
объяснение. Процесс возвращает 1, чтобы скрипты и CI могли реагировать».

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
[ RUN      ] ddl.create_table_adds_to_catalog
[       OK ] ddl.create_table_adds_to_catalog (0 ms)
...
Итого: 134 пройдено, 0 провалено (1 ms)
```

**Что сказать:** «134 теста: 80 с этапов 0–1 и 54 новых. Новые проверяют схему,
каталог, DDL-исполнитель и преобразования значений».

---

## 7. Тесты по группам

```bat
build-mingw\minidb_tests.exe --filter=schema
build-mingw\minidb_tests.exe --filter=catalog
build-mingw\minidb_tests.exe --filter=ddl
```

Печатают только выбранную группу и итог вида `Итого: N пройдено, 0 провалено`.
Полный список:

```bat
build-mingw\minidb_tests.exe --list
```

**Важно:** фильтр ищет подстроку во всём имени теста.

---

## 8. Строгая Release-сборка

```bat
cmake -S . -B build-werror -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DMINIDB_WERROR=ON
cmake --build build-werror -j
build-werror\minidb_tests.exe
```

Ожидаемо: сборка без предупреждений и `134 пройдено, 0 провалено`.

**Что сказать:** «Флаг `MINIDB_WERROR=ON` превращает любое предупреждение компилятора
в ошибку. Release-сборка проходит — значит, код чистый».

---

## 9. Порядок демонстрации на 3 минуты

1. `--version` — 5 секунд: программа собирается и запускается.
2. `-f tests\sql\stage2_demo.sql` — 30 секунд: `CREATE TABLE`, `DESCRIBE`, `DROP TABLE`.
3. `data\demo.mdb < tests\sql\stage2_repl_input.txt` — 30 секунд: `.tables`, `.schema`,
   дубликат таблицы и отсутствующая таблица.
4. Интерактивный запуск и многострочный `CREATE TABLE` — 20 секунд: приглашение
   `minidb>` / `minidb->`.
5. `scripts\test.bat` — 30 секунд: 134 теста, все зелёные.
6. Показать `CHANGELOG.md` и `docs/defense.md` — 30 секунд: видно план и порядок работы.

Итого около 2–3 минут без спешки.

---

## 10. Чего сейчас нет (чтобы не обещать лишнего)

- Таблицы живут только в памяти: после выхода каталог пуст, файл БД не создаётся.
- Нет строк: `INSERT` и `SELECT` пока только разбираются, исполнение — этапы 3–4.
- Нет индексов: `.tables` показывает число колонок, а не строк и индексов.
- Нет `ALTER TABLE`, `DROP TABLE IF EXISTS`, `CREATE INDEX`, внешних ключей и `CHECK`.
- `DEFAULT` ограничен константной арифметикой; функции в `DEFAULT` запрещены.
- `ORDER BY`, `GROUP BY`, `LIMIT`, `JOIN`, `UPDATE`, `DELETE` ещё не разбираются.
- Нет транзакций и WAL — этап 7.

Если спросят «а данные сохраняются?» — честный ответ: «пока нет, каталог в памяти;
хранение в файле начинается на этапе 3».

---

## 11. Если что-то не работает

| Симптом | Причина | Что сделать |
|---------|---------|-------------|
| `cmake` не найден | CMake не в `PATH` | добавить `C:\Program Files\CMake\bin` в `PATH` |
| Ошибка генератора в `build/` | IDE создала каталог с другим генератором | собирать в `build-mingw` (так делают скрипты) |
| Ошибка про `build-werror` из другого пути | остался старый `CMakeCache.txt` | удалить `build-werror` и пересоздать |
| `E-TABLE-02` на `CREATE TABLE` | таблица с таким именем уже есть в сессии | выбрать другое имя или `DROP TABLE` |
| `E-TABLE-01` на `DESCRIBE` | таблица не создана в этой сессии | сначала `CREATE TABLE` |
| Порядок `OK` и `ОШИБКА` странный | stdout и stderr — разные потоки | перенаправить оба в файл: `> out.txt 2>&1` |
| Тесты не найдены в `ctest` | тесты отключены при конфигурации | `-DMINIDB_BUILD_TESTS=ON` (по умолчанию включены) |
