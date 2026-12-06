-- ============================================================================
--  MiniDB — демонстрация восстановления после «сбоя» (этап 7)
--
--  Выполняется на файле, где уже есть данные stage7_demo.sql. Скрипт открывает
--  транзакцию и вставляет строку БЕЗ COMMIT. После завершения процесса
--  (активная транзакция = имитация сбоя) при повторном открытии незафиксированное
--  изменение откатывается по журналу WAL.
--
--  Запуск:
--    build-mingw\minidb.exe --no-color data\stage7.mdb -f tests\sql\stage7_crash.sql
--    build-mingw\minidb.exe --no-color data\stage7.mdb -f tests\sql\stage7_reopen.sql
-- ============================================================================

BEGIN;
INSERT INTO accounts (id, owner, balance) VALUES (99, 'Призрак', 999);
UPDATE accounts SET balance = balance + 1000 WHERE id = 1;
