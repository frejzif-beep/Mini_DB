-- ============================================================================
--  MiniDB — демонстрация этапа 3 (storage engine и персистентность)
--
--  Создаёт таблицу, вставляет строки с DEFAULT, читает их через SELECT *
--  и COUNT(*). Данные лежат в файле *.mdb и переживают перезапуск.
--
--  Запуск:
--    del data\stage3.mdb
--    build-mingw\minidb.exe --no-color data\stage3.mdb -f tests\sql\stage3_demo.sql
-- ============================================================================

CREATE TABLE users (
    id     INT PRIMARY KEY,
    name   VARCHAR(50) NOT NULL,
    age    INT DEFAULT 18,
    active BOOL DEFAULT TRUE
);

INSERT INTO users (id, name, age) VALUES
    (1, 'Анна', 30),
    (2, 'Борис', 41),
    (3, 'Вера', 25);

INSERT INTO users (id, name) VALUES (4, 'Глеб');

SELECT * FROM users;

SELECT id, name FROM users;

SELECT COUNT(*) FROM users;
