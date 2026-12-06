# MiniDB — грамматика поддерживаемого SQL

Документ описывает подмножество SQL, которое MiniDB понимает на этапе 8.
Запись в форме Бэкуса—Наура упрощена: `*` — ноль или более, `?` — необязательно,
`|` — альтернатива, `[...]` — группировка.

Общие правила:

- регистр ключевых слов и имён не важен (`SELECT` = `select`, `Users` = `users`);
- каждый запрос заканчивается `;` (в интерактивном REPL можно вводить
  многострочно, точка с запятой завершает запрос);
- комментарии: `-- до конца строки`;
- строки заключаются в одинарные кавычки, `''` внутри строки — это один символ `'`;
- числа: целые (`42`) и с плавающей точкой (`1.5`, `0.25`).

---

## 1. Инструкции

```
statement      := create_table
                | drop_table
                | create_index
                | drop_index
                | describe
                | insert
                | select
                | update
                | delete
                | explain
                | transaction ;

create_table   := CREATE TABLE name '(' column_def (',' column_def)* ')' ;

column_def     := name type constraint* ;

type           := INT | INTEGER
                | BIGINT
                | DOUBLE | REAL
                | BOOL | BOOLEAN
                | VARCHAR '(' integer ')' | TEXT ;

constraint     := PRIMARY KEY
                | NOT NULL
                | UNIQUE
                | DEFAULT expression ;

drop_table     := DROP TABLE name ;

create_index   := CREATE [UNIQUE] INDEX name ON name '(' name ')' ;

drop_index     := DROP INDEX name ;

describe       := (DESCRIBE | DESC) name ;

insert         := INSERT INTO name [ '(' name (',' name)* ')' ]
                  VALUES row (',' row)* ;

row            := '(' expression (',' expression)* ')' ;

select         := SELECT [DISTINCT] select_item (',' select_item)*
                  [ FROM table_ref join_clause* ]
                  [ WHERE expression ]
                  [ GROUP BY expression (',' expression)* ]
                  [ HAVING expression ]
                  [ ORDER BY order_item (',' order_item)* ]
                  [ LIMIT integer ]
                  [ OFFSET integer ] ;

table_ref      := name [ [AS] alias ] ;

join_clause    := [INNER] JOIN table_ref ON expression
                | LEFT [OUTER] JOIN table_ref ON expression ;

select_item    := '*'
                | expression [ [AS] alias ] ;

order_item     := expression [ ASC | DESC ] ;

aggregate      := COUNT '(' ( '*' | expression ) ')'
                | SUM '(' expression ')'
                | AVG '(' expression ')'
                | MIN '(' expression ')'
                | MAX '(' expression ')' ;

update         := UPDATE name SET assignment (',' assignment)* [ WHERE expression ] ;

assignment     := name '=' expression ;

delete         := DELETE FROM name [ WHERE expression ] ;

explain        := EXPLAIN statement ;

transaction    := BEGIN | COMMIT | ROLLBACK | CHECKPOINT ;
```

Примечания:

- `SELECT` без `FROM` вычисляет константное выражение: `SELECT 1 + 2 * 3;`.
- `ORDER BY` может содержать несколько ключей; по умолчанию — `ASC`.
- `LIMIT` и `OFFSET` — неотрицательные целые; `LIMIT` указывается раньше
  `OFFSET`. `LIMIT 0` возвращает пустой результат.
- `EXPLAIN` принимает любую инструкцию, включая `SELECT`, `UPDATE` и `DELETE`.
- `UPDATE`/`DELETE` без `WHERE` обрабатывают все строки таблицы.
- `CREATE INDEX` строит индекс по одной колонке; `CREATE UNIQUE INDEX`
  дополнительно запрещает повторяющиеся значения. Для `PRIMARY KEY` и `UNIQUE`
  уникальный индекс создаётся автоматически.
- `IndexScan` выбирается для предиката `колонка <оп> литерал` (`=`, `<`, `<=`,
  `>`, `>=`, в том числе с литералом слева и внутри `AND`). `OR`, `IN`,
  `BETWEEN` и `LIKE` пока идут через `SeqScan`.
- `JOIN` соединяет таблицы по условию `ON`; `INNER` — только пары, `LEFT` —
  все строки левой таблицы, отсутствующие колонки правой заполняются `NULL`.
  Можно указать несколько `JOIN` подряд.
- `GROUP BY` группирует строки по значениям выражений; агрегаты считаются
  внутри группы. Без `GROUP BY` все строки образуют одну группу.
- `HAVING` фильтрует группы после агрегатов и может ссылаться на агрегаты.
  Неагрегированные колонки в `SELECT`/`HAVING` должны входить в `GROUP BY`.
- `ORDER BY` может сортировать по агрегату или его алиасу.
- `BEGIN` открывает транзакцию; вложенный `BEGIN` — ошибка `E-TXN-01`
  (`TRANSACTION_ALREADY_ACTIVE`). `COMMIT` фиксирует изменения, `ROLLBACK`
  откатывает их к состоянию до `BEGIN`.
- `COMMIT`/`ROLLBACK` без активной транзакции — ошибка `E-TXN-02`
  (`NO_ACTIVE_TRANSACTION`).
- `CHECKPOINT` сбрасывает грязные страницы на диск и очищает журнал WAL;
  внутри транзакции он запрещён (ошибка `E-TXN-01`).
- DDL (`CREATE`/`DROP`) внутри транзакции не поддерживается (кроме `DESCRIBE`)
  и возвращает `E-INT-02` (`NOT_IMPLEMENTED`); после `COMMIT`/`ROLLBACK`
  DDL снова разрешён.
- Вне явной транзакции каждая инструкция `INSERT`/`UPDATE`/`DELETE`
  автозафиксируется: изменения сбрасываются на диск сразу.
- Явная транзакция удерживает блокировку затронутых таблиц до `COMMIT`/`ROLLBACK`.
  Параллельная инструкция из другого потока, конфликтующая по блокировке, ждёт
  и при превышении таймаута получает `E-TXN-03` (`LOCK_TIMEOUT`), а при взаимной
  блокировке — `E-TXN-04` (`DEADLOCK_DETECTED`). Вне явной транзакции блокировки
  снимаются сразу после инструкции.

---

## 2. Выражения

Приоритет от низкого к высокому:

```
expression     := or_expr ;

or_expr        := and_expr ( OR and_expr )* ;

and_expr       := not_expr ( AND not_expr )* ;

not_expr       := NOT not_expr
                | predicate ;

predicate      := additive [ comparison additive ]
                | additive IS [NOT] NULL
                | additive [NOT] LIKE additive
                | additive [NOT] IN '(' expression (',' expression)* ')'
                | additive [NOT] BETWEEN additive AND additive ;

comparison     := '=' | '<>' | '!=' | '<' | '<=' | '>' | '>=' ;

additive       := multiplicative ( ('+' | '-') multiplicative )* ;

multiplicative := unary ( ('*' | '/' | '%') unary )* ;

unary          := ('+' | '-') unary
                | primary ;

primary        := literal
                | column_ref
                | function_call
                | '(' expression ')' ;

column_ref     := [ name '.' ] name ;

function_call  := name '(' ( '*' | [ expression (',' expression)* ] ) ')' ;

literal        := NULL | TRUE | FALSE
                | integer | number
                | string ;
```

Примечания:

- `AND` связывает сильнее `OR`; `NOT` применяется к предикату.
- `IS NULL`, `LIKE`, `IN` и `BETWEEN` — предикаты, а не обычные операторы;
  их результат имеет тип `BOOL` или `NULL`.
- `BETWEEN` включает границы: `x BETWEEN a AND b` равносильно
  `x >= a AND x <= b`.
- `IN` — список значений, не подзапрос.
- `LIKE` учитывает UTF-8: `_` — один символ, `%` — любая последовательность.

---

## 3. Типы и приведение

| Тип | Запись | Примечание |
|-----|--------|------------|
| `INT` | `INT`, `INTEGER` | 32-битное целое |
| `BIGINT` | `BIGINT` | 64-битное целое |
| `DOUBLE` | `DOUBLE`, `REAL` | число с плавающей точкой |
| `BOOL` | `BOOL`, `BOOLEAN` | `TRUE` / `FALSE` |
| `VARCHAR(n)` | `VARCHAR(n)`, `TEXT` | строка до `n` символов UTF-8 |

При вставке и обновлении значения приводятся к типу колонки; при
невозможности возвращается `E-TYPE-01`. Арифметика `INT`/`BIGINT` даёт
`BIGINT`, участие `DOUBLE` — `DOUBLE`.

---

## 4. Функции

| Функция | Аргументы | Результат |
|---------|-----------|-----------|
| `LOWER(s)` | 1 | строка в нижнем регистре |
| `UPPER(s)` | 1 | строка в верхнем регистре |
| `LENGTH(s)` | 1 | число символов UTF-8 |
| `ABS(x)` | 1 | модуль числа |
| `COUNT(*)` | — | число строк (агрегат) |
| `COUNT(x)` | 1 | число не-NULL значений (агрегат) |

`COUNT` вычисляется агрегатным путём, остальные функции — над одной строкой.
`NULL` на входе даёт `NULL` на выходе.

---

## 5. Трёхзначная логика

Предикаты и логические операции работают с тремя значениями:
`TRUE`, `FALSE`, `NULL`.

| Выражение | Результат |
|-----------|-----------|
| `NULL = 1` | `NULL` |
| `NULL AND FALSE` | `FALSE` |
| `NULL AND TRUE` | `NULL` |
| `NULL OR TRUE` | `TRUE` |
| `NULL OR FALSE` | `NULL` |
| `NOT NULL` | `NULL` |
| `NULL IS NULL` | `TRUE` |
| `NULL IS NOT NULL` | `FALSE` |

В `WHERE` строка проходит только при `TRUE`; `FALSE` и `NULL` её отбрасывают.

---

## 6. Примеры

```sql
-- DDL
CREATE TABLE employees (
    id     INT PRIMARY KEY,
    name   VARCHAR(50) NOT NULL,
    city   VARCHAR(50),
    salary INT,
    active BOOL DEFAULT TRUE
);

-- INSERT нескольких строк
INSERT INTO employees (id, name, city, salary) VALUES
    (1, 'Анна', 'Москва', 120000),
    (2, 'Борис', 'Казань', 90000);

-- SELECT с фильтром, сортировкой и срезом
SELECT name, salary
FROM employees
WHERE salary >= 100000 AND city IN ('Москва', 'Казань')
ORDER BY salary DESC, name ASC
LIMIT 10 OFFSET 0;

-- DISTINCT и LIKE
SELECT DISTINCT city FROM employees WHERE name LIKE 'А%';

-- BETWEEN и IS NULL
SELECT name FROM employees WHERE salary BETWEEN 90000 AND 150000;
SELECT name FROM employees WHERE salary IS NULL;

-- UPDATE с WHERE и без
UPDATE employees SET salary = salary + 10000 WHERE id = 1;
UPDATE employees SET active = FALSE;

-- DELETE с WHERE и без
DELETE FROM employees WHERE salary < 100000;
DELETE FROM employees;

-- Индексы
CREATE INDEX idx_employees_city ON employees (city);
CREATE UNIQUE INDEX idx_employees_name ON employees (name);
DROP INDEX idx_employees_city;

-- JOIN и агрегаты
SELECT d.name, COUNT(*), SUM(e.salary)
FROM employees e JOIN departments d ON e.dept_id = d.id
GROUP BY d.name
HAVING COUNT(*) >= 2
ORDER BY SUM(e.salary) DESC;

SELECT d.name, e.name
FROM departments d LEFT JOIN employees e ON d.id = e.dept_id;

SELECT COUNT(*), SUM(salary), AVG(salary), MIN(salary), MAX(salary)
FROM employees;

-- EXPLAIN покажет IndexScan, если индекс подходит
EXPLAIN SELECT name FROM employees WHERE id = 1;
EXPLAIN SELECT name FROM employees WHERE salary > 100000 ORDER BY salary DESC;
EXPLAIN SELECT d.name, COUNT(*) FROM employees e JOIN departments d
    ON e.dept_id = d.id GROUP BY d.name;
```

---

## 7. Что пока не поддерживается

- `RIGHT JOIN` и `FULL JOIN`, `UNION`.
- `COUNT(DISTINCT ...)`.
- `BEGIN`/`COMMIT`/`ROLLBACK` — этап 7.
- Подзапросы (`IN (SELECT ...)`, скалярные), `CAST`, `DATE`/`TIMESTAMP`.
- `ALTER TABLE`, `VIEW`, `TRIGGER`, хранимые процедуры.

При попытке использовать неподдерживаемую конструкцию возвращается понятная
ошибка с кодом (`E-PARSE-01` для синтаксиса, `E-INT-02`/`E-INT-03` для
неподдерживаемых возможностей).
