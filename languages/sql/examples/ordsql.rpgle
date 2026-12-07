**FREE
// Embedded SQL in RPG: rows added and changed with host variables, one
// row read with SELECT INTO, all rows of one customer with a cursor, and
// a transaction rolled back. Compile with
//   CRTSQLRPG PGM(ORDSQL) SRCSTMF(ordsql.rpgle)
dcl-s id int(10);
dcl-s cust char(6);
dcl-s amount packed(9:0);
dcl-s total packed(9:0);
dcl-s rows int(10);

exec sql CREATE TABLE SQLDEMO/ORDERS (ID INT, CUST CHAR(6), AMOUNT INT,
                                      PRIMARY KEY (ID));
dsply 'CREATE TABLE: ' + %char(SQLCODE);

for id = 1 to 5;
  if id = 2 or id = 4;
    cust = 'BOB';
  else;
    cust = 'ADA';
  endif;
  amount = id * 100;
  exec sql INSERT INTO SQLDEMO/ORDERS VALUES (:id, :cust, :amount);
endfor;

exec sql SELECT CUST, AMOUNT INTO :cust, :amount
           FROM SQLDEMO/ORDERS WHERE ID = 4;
dsply 'Order 4: ' + %trim(cust) + ' ' + %char(amount);

cust = 'ADA';
exec sql DECLARE ADAS CURSOR FOR
           SELECT ID, AMOUNT FROM SQLDEMO/ORDERS WHERE CUST = :cust
            ORDER BY AMOUNT DESC;
exec sql OPEN ADAS;
exec sql FETCH ADAS INTO :id, :amount;
dow SQLCODE = 0;
  total += amount;
  dsply 'ADA order ' + %char(id) + ': ' + %char(amount);
  exec sql FETCH ADAS INTO :id, :amount;
enddo;
dsply 'ADA total: ' + %char(total) + ', then SQLSTATE ' + SQLSTATE;
exec sql CLOSE ADAS;

exec sql BEGIN;
exec sql DELETE FROM SQLDEMO/ORDERS WHERE CUST = 'BOB';
rows = SQLROWS;
exec sql ROLLBACK;
exec sql SELECT COUNT(*) INTO :id FROM SQLDEMO/ORDERS;
dsply 'Deleted ' + %char(rows) + ', rolled back, rows: ' + %char(id);

exec sql DELETE FROM SQLDEMO/ORDERS WHERE ID = 99;
dsply 'Nothing to delete: ' + %char(SQLCODE);
exec sql DROP TABLE SQLDEMO/ORDERS;
*inlr = *on;
