-- Проверка персистентности: выполняется после stage4_demo.sql на том же файле.
-- Здесь должны остаться только сотрудники с зарплатой >= 100000.
SELECT id, name, salary FROM employees ORDER BY id;
SELECT COUNT(*) FROM employees;
