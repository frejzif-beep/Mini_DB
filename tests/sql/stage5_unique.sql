-- ============================================================================
--  MiniDB — демонстрация уникального индекса (этап 5)
--
--  Скрипт намеренно завершается ошибкой E-CONST-03: вставка повторяющегося
--  значения в колонку с уникальным индексом должна быть отклонена.
--
--  Запуск:
--    del data\stage5_unique.mdb
--    build-mingw\minidb.exe --no-color data\stage5_unique.mdb -f tests\sql\stage5_unique.sql
-- ============================================================================

CREATE TABLE codes (
    id   INT PRIMARY KEY,
    code INT
);

INSERT INTO codes (id, code) VALUES (1, 100), (2, 200), (3, 300);

CREATE UNIQUE INDEX idx_codes_code ON codes (code);
SELECT * FROM codes WHERE code = 200;

-- Ожидаемая ошибка: значение 200 уже существует.
INSERT INTO codes (id, code) VALUES (4, 200);
