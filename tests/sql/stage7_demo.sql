-- ============================================================================
--  MiniDB — демонстрация этапа 7 (транзакции, WAL и восстановление)
--
--  BEGIN/COMMIT/ROLLBACK, откат незафиксированных изменений, CHECKPOINT
--  и восстановление после «сбоя».
--
--  Запуск:
--    del data\stage7.mdb data\stage7.mdb.wal
--    build-mingw\minidb.exe --no-color data\stage7.mdb -f tests\sql\stage7_demo.sql
--    build-mingw\minidb.exe --no-color data\stage7.mdb -f tests\sql\stage7_reopen.sql
-- ============================================================================

CREATE TABLE accounts (
    id      INT PRIMARY KEY,
    owner   VARCHAR(20),
    balance INT
);

-- Автозафиксированные вставки: каждая инструкция — своя транзакция.
INSERT INTO accounts (id, owner, balance) VALUES (1, 'Анна', 100);
INSERT INTO accounts (id, owner, balance) VALUES (2, 'Борис', 200);

-- Транзакция с COMMIT: изменения сохраняются.
BEGIN;
INSERT INTO accounts (id, owner, balance) VALUES (3, 'Вера', 300);
UPDATE accounts SET balance = balance + 50 WHERE id = 1;
COMMIT;

-- Итог после зафиксированной транзакции: три счёта, баланс Анны 150.
SELECT * FROM accounts ORDER BY id;

-- Транзакция с ROLLBACK: изменения отбрасываются.
BEGIN;
INSERT INTO accounts (id, owner, balance) VALUES (4, 'Глеб', 400);
UPDATE accounts SET balance = 0 WHERE id = 2;
ROLLBACK;

-- Итог после отката: по-прежнему три счёта, баланс Бориса 200.
SELECT * FROM accounts ORDER BY id;

-- CHECKPOINT сбрасывает страницы на диск и очищает журнал WAL.
CHECKPOINT;

-- Ещё одна зафиксированная транзакция после контрольной точки.
BEGIN;
INSERT INTO accounts (id, owner, balance) VALUES (5, 'Дина', 500);
COMMIT;

SELECT COUNT(*) AS accounts, SUM(balance) AS total FROM accounts;
