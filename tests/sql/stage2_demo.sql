-- ============================================================================
--  MiniDB — демонстрация этапа 2 (каталог и DDL)
--
--  Проверяет CREATE TABLE с ограничениями и DEFAULT, DESCRIBE и DROP TABLE.
--  Каталог живёт в памяти сессии: после выхода таблицы исчезают.
--
--  Запуск: build-mingw\minidb.exe --no-color data\demo.mdb -f tests\sql\stage2_demo.sql
-- ============================================================================

CREATE TABLE users (
    id   INT PRIMARY KEY,
    name VARCHAR(50) NOT NULL,
    age  INT DEFAULT 18
);

DESCRIBE users;

CREATE TABLE orders (
    id      INT PRIMARY KEY,
    user_id INT NOT NULL,
    amount  DOUBLE DEFAULT 0.0
);

DESCRIBE orders;

DROP TABLE orders;
