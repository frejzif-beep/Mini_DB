-- ============================================================================
--  MiniDB — демонстрация этапа 6 (агрегация и JOIN)
--
--  INNER JOIN и LEFT JOIN, COUNT/SUM/AVG/MIN/MAX, GROUP BY, HAVING,
--  ORDER BY по агрегату и EXPLAIN.
--
--  Запуск:
--    del data\stage6.mdb
--    build-mingw\minidb.exe --no-color data\stage6.mdb -f tests\sql\stage6_demo.sql
-- ============================================================================

CREATE TABLE departments (
    id   INT PRIMARY KEY,
    name VARCHAR(20)
);

CREATE TABLE employees (
    id      INT PRIMARY KEY,
    name    VARCHAR(20),
    dept_id INT,
    salary  INT
);

INSERT INTO departments (id, name) VALUES (1, 'IT'), (2, 'Sales'), (3, 'HR');

INSERT INTO employees (id, name, dept_id, salary) VALUES
    (1, 'Анна',  1, 100),
    (2, 'Борис', 1, 200),
    (3, 'Вера',  2, 150),
    (4, 'Глеб',  2, NULL),
    (5, 'Дина',  9, 300);

-- INNER JOIN: сотрудники вместе с отделом.
EXPLAIN SELECT e.name, d.name FROM employees e JOIN departments d
    ON e.dept_id = d.id;
SELECT e.name, d.name
FROM employees e JOIN departments d ON e.dept_id = d.id
ORDER BY e.id;

-- LEFT JOIN: отдел HR без сотрудников получает NULL.
SELECT d.name, e.name
FROM departments d LEFT JOIN employees e ON d.id = e.dept_id
ORDER BY d.id, e.id;

-- Глобальные агрегаты: NULL в salary не учитывается.
SELECT COUNT(*), SUM(salary), AVG(salary), MIN(salary), MAX(salary)
FROM employees;

-- GROUP BY + HAVING + ORDER BY по агрегату.
SELECT d.name, COUNT(*) AS cnt, SUM(e.salary) AS total
FROM employees e JOIN departments d ON e.dept_id = d.id
GROUP BY d.name
HAVING COUNT(*) >= 2
ORDER BY total DESC;
