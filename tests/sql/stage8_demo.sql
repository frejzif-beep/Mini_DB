-- ============================================================================
--  MiniDB — демонстрация этапа 8 (блокировки и многопользовательский режим)
--
--  Транзакции защищают данные блокировками: явная транзакция держит
--  монопольную блокировку таблицы до COMMIT/ROLLBACK, автозафиксированные
--  инструкции берут разделяемую (чтение) или монопольную (запись) блокировку
--  на время выполнения. Счётчики блокировок видны в `.stats`.
--
--  Запуск:
--    del data\stage8.mdb data\stage8.mdb.wal
--    build-mingw\minidb.exe --no-color data\stage8.mdb -f tests\sql\stage8_demo.sql
-- ============================================================================

CREATE TABLE accounts (
    id      INT PRIMARY KEY,
    owner   VARCHAR(20),
    balance INT
);

-- Автозафиксированные вставки: каждая берёт монопольную блокировку таблицы.
INSERT INTO accounts (id, owner, balance) VALUES (1, 'Анна', 100);
INSERT INTO accounts (id, owner, balance) VALUES (2, 'Борис', 200);

-- Явная транзакция: блокировка таблицы удерживается до COMMIT.
BEGIN;
INSERT INTO accounts (id, owner, balance) VALUES (3, 'Вера', 300);
UPDATE accounts SET balance = balance + 50 WHERE id = 1;
COMMIT;

-- Чтение после фиксации: разделяемая блокировка на время запроса.
SELECT * FROM accounts ORDER BY id;

-- Транзакция с ROLLBACK: блокировка снимается, изменения отбрасываются.
BEGIN;
INSERT INTO accounts (id, owner, balance) VALUES (4, 'Глеб', 400);
ROLLBACK;

SELECT COUNT(*) AS accounts, SUM(balance) AS total FROM accounts;
