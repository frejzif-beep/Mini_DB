-- ============================================================================
--  MiniDB — демонстрация этапа 4 (DML: WHERE, ORDER BY, UPDATE, DELETE)
--
--  Показывает фильтрацию, сортировку, LIMIT/OFFSET, DISTINCT, LIKE, IN,
--  BETWEEN, UPDATE и DELETE на таблице сотрудников.
--
--  Запуск:
--    del data\stage4.mdb
--    build-mingw\minidb.exe --no-color data\stage4.mdb -f tests\sql\stage4_demo.sql
-- ============================================================================

CREATE TABLE employees (
    id     INT PRIMARY KEY,
    name   VARCHAR(50) NOT NULL,
    city   VARCHAR(50),
    salary INT,
    active BOOL DEFAULT TRUE
);

INSERT INTO employees (id, name, city, salary) VALUES
    (1, 'Анна',   'Москва',    120000),
    (2, 'Борис',  'Казань',     90000),
    (3, 'Вера',   'Москва',    150000),
    (4, 'Глеб',   'Омск',       NULL),
    (5, 'Дарья',  'Казань',    110000);

-- WHERE: сотрудники с зарплатой не ниже 100000.
SELECT name, salary FROM employees WHERE salary >= 100000;

-- ORDER BY + LIMIT: три самых высоких зарплаты.
SELECT name, salary FROM employees ORDER BY salary DESC LIMIT 3;

-- LIMIT + OFFSET: вторая страница по 2 строки.
SELECT id, name FROM employees ORDER BY id LIMIT 2 OFFSET 2;

-- DISTINCT: уникальные города.
SELECT DISTINCT city FROM employees ORDER BY city;

-- LIKE: имена, заканчивающиеся на «а».
SELECT name FROM employees WHERE name LIKE '%а';

-- IN: сотрудники из Москвы или Омска.
SELECT name FROM employees WHERE city IN ('Москва', 'Омск');

-- BETWEEN: зарплата в диапазоне.
SELECT name, salary FROM employees WHERE salary BETWEEN 90000 AND 120000;

-- NULL: сотрудники без указанной зарплаты.
SELECT name FROM employees WHERE salary IS NULL;

-- UPDATE с WHERE: поднять зарплату Анне.
UPDATE employees SET salary = salary + 10000 WHERE id = 1;
SELECT name, salary FROM employees WHERE id = 1;

-- UPDATE без WHERE: деактивировать всех.
UPDATE employees SET active = FALSE;

-- DELETE с WHERE: удалить сотрудников с зарплатой ниже 100000.
DELETE FROM employees WHERE salary < 100000;

SELECT id, name, salary FROM employees ORDER BY id;

-- EXPLAIN: упрощённый план запроса.
EXPLAIN SELECT name FROM employees WHERE salary > 100000 ORDER BY salary DESC LIMIT 2;

SELECT COUNT(*) FROM employees;
