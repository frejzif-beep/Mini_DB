-- ============================================================================
--  MiniDB — демонстрация этапа 1 (SQL-фронтенд)
--
--  Скрипт проверяет, что лексер и парсер понимают все конструкции этапа:
--  CREATE TABLE с ограничениями, INSERT нескольких строк, SELECT.
--  Начиная с этапа 3 эти инструкции ещё и исполняются на реальном файле.
--  Разбор WHERE проверяют unit-тесты парсера; исполнение WHERE — этап 4.
--
--  Запуск: build-mingw\minidb.exe data\demo.mdb -f tests\sql\stage1_demo.sql
-- ============================================================================

CREATE TABLE users (
    id   INT PRIMARY KEY,
    name VARCHAR(50) NOT NULL,
    age  INT
);

INSERT INTO users (id, name, age) VALUES (1, 'Анна', 30), (2, 'Борис', 41);

SELECT * FROM users;

SELECT id, name FROM users;

SELECT COUNT(*) FROM users;
