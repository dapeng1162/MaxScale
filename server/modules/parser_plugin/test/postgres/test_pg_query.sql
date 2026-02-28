SELECT * FROM users WHERE id = 1
SELECT * FROM schema1.table1 t1 JOIN schema2.table2 t2 ON t1.id = t2.id
SELECT func1(x), func2(y) FROM mytable
INSERT INTO test_table VALUES (1, 'hello')
UPDATE schema1.users SET name = 'John' WHERE id = 1
DELETE FROM accounts WHERE status = 'inactive'
SELECT * FROM t1 WHERE complex_func(attr1) > 0 AND another_func(attr2) = 1
CREATE TABLE new_table AS SELECT * FROM existing_table
