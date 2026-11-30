-- Проверка персистентности: выполняется после stage6_demo.sql на том же файле.
-- JOIN и агрегаты снова работают на данных, прочитанных с диска.
SELECT COUNT(*), SUM(salary), AVG(salary) FROM employees;
SELECT d.name, COUNT(*)
FROM employees e JOIN departments d ON e.dept_id = d.id
GROUP BY d.name
ORDER BY d.name;
