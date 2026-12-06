-- Проверка персистентности: выполняется после stage7_demo.sql на том же файле.
-- Зафиксированные транзакции пережили перезапуск, откатанные — нет.
SELECT * FROM accounts ORDER BY id;
SELECT COUNT(*) AS accounts, SUM(balance) AS total FROM accounts;
