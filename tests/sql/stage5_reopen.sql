-- Проверка персистентности: выполняется после stage5_demo.sql на том же файле.
-- Индекс PRIMARY KEY сохранён в каталоге и снова используется при поиске.
SELECT * FROM orders WHERE id = 3;
SELECT COUNT(*) FROM orders;
