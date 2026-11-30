-- ============================================================================
--  MiniDB — демонстрация этапа 5 (B+Tree-индексы)
--
--  PRIMARY KEY автоматически создаёт уникальный индекс. Дополнительные
--  индексы создаются через CREATE [UNIQUE] INDEX. EXPLAIN показывает
--  IndexScan, а SELECT находит строки через индекс.
--
--  Запуск:
--    del data\stage5.mdb
--    build-mingw\minidb.exe --no-color data\stage5.mdb -f tests\sql\stage5_demo.sql
-- ============================================================================

CREATE TABLE orders (
    id       INT PRIMARY KEY,
    customer VARCHAR(50),
    amount   INT
);

INSERT INTO orders (id, customer, amount) VALUES
    (1, 'Анна',  120),
    (2, 'Борис',  90),
    (3, 'Вера',  150),
    (4, 'Анна',  200),
    (5, 'Глеб',   75);

-- PRIMARY KEY: индекс создан автоматически.
EXPLAIN SELECT * FROM orders WHERE id = 3;
SELECT * FROM orders WHERE id = 3;

-- Обычный индекс по колонке customer.
CREATE INDEX idx_orders_customer ON orders (customer);
EXPLAIN SELECT id FROM orders WHERE customer = 'Анна';
SELECT id FROM orders WHERE customer = 'Анна' ORDER BY id;

-- Уникальный индекс по amount: все значения различны.
CREATE UNIQUE INDEX idx_orders_amount ON orders (amount);
EXPLAIN SELECT id FROM orders WHERE amount > 100;
SELECT id FROM orders WHERE amount > 100 ORDER BY id;

-- Удаление индексов возвращает планировщик к SeqScan.
DROP INDEX idx_orders_amount;
DROP INDEX idx_orders_customer;
EXPLAIN SELECT id FROM orders WHERE customer = 'Анна';

SELECT COUNT(*) FROM orders;
