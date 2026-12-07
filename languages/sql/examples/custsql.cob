      * Embedded SQL in COBOL: a table made with SQL, rows added,
      * changed and read back with host variables, one row with
      * SELECT INTO and all rows with a cursor. Compile with
      *   CRTSQLCBL PGM(CUSTSQL) SRCSTMF(custsql.cob)
       IDENTIFICATION DIVISION.
       PROGRAM-ID. CUSTSQL.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
           EXEC SQL INCLUDE SQLCA END-EXEC.
       01  WS-ID             PIC 9(4).
       01  WS-NAME           PIC X(12).
       01  WS-BAL            PIC S9(7).
       01  WS-MIN            PIC S9(7).
       01  WS-COUNT          PIC 9(4).
       01  SHOW-BAL          PIC -(6)9.
       PROCEDURE DIVISION.
           EXEC SQL
               CREATE TABLE SQLDEMO/CUSTOMER (ID INT PRIMARY KEY,
                   NAME CHAR(12), BAL INT)
           END-EXEC
           DISPLAY "CREATE TABLE: " SQLCODE " " SQLSTATE
           PERFORM VARYING WS-ID FROM 1 BY 1 UNTIL WS-ID > 4
               EVALUATE WS-ID
                   WHEN 1 MOVE "Ada" TO WS-NAME
                   WHEN 2 MOVE "Grace" TO WS-NAME
                   WHEN 3 MOVE "Linus" TO WS-NAME
                   WHEN 4 MOVE "O'Hara" TO WS-NAME
               END-EVALUATE
               COMPUTE WS-BAL = WS-ID * 100 - 250
               EXEC SQL
                   INSERT INTO SQLDEMO/CUSTOMER
                       VALUES (:WS-ID, :WS-NAME, :WS-BAL)
               END-EXEC
           END-PERFORM
           DISPLAY "INSERT: " SQLCODE " rows " SQLROWS
           EXEC SQL
               INSERT INTO SQLDEMO/CUSTOMER VALUES (2, 'Again', 0)
           END-EXEC
           DISPLAY "Same key: " SQLCODE " " SQLSTATE
           MOVE 2 TO WS-ID
           EXEC SQL
               SELECT NAME, BAL INTO :WS-NAME, :WS-BAL
                 FROM SQLDEMO/CUSTOMER WHERE ID = :WS-ID
           END-EXEC
           MOVE WS-BAL TO SHOW-BAL
           DISPLAY "Customer 2: " WS-NAME SHOW-BAL " " SQLCODE
           MOVE 9 TO WS-ID
           EXEC SQL
               SELECT NAME INTO :WS-NAME FROM SQLDEMO/CUSTOMER
                WHERE ID = :WS-ID
           END-EXEC
           DISPLAY "Customer 9: " SQLCODE " " SQLSTATE
           MOVE 100 TO WS-BAL
           EXEC SQL
               UPDATE SQLDEMO/CUSTOMER SET BAL = BAL + 25
                WHERE BAL < :WS-BAL
           END-EXEC
           DISPLAY "UPDATE: " SQLCODE " rows " SQLROWS
           EXEC SQL
               DECLARE C1 CURSOR FOR SELECT ID, NAME, BAL
                 FROM SQLDEMO/CUSTOMER WHERE BAL > :WS-MIN
                 ORDER BY NAME
           END-EXEC
           MOVE -200 TO WS-MIN
           EXEC SQL OPEN C1 END-EXEC
           PERFORM UNTIL SQLCODE NOT = 0
               EXEC SQL FETCH C1 INTO :WS-ID, :WS-NAME, :WS-BAL
               END-EXEC
               IF SQLCODE = 0
                   MOVE WS-BAL TO SHOW-BAL
                   DISPLAY "Row: " WS-ID " " WS-NAME SHOW-BAL
               END-IF
           END-PERFORM
           DISPLAY "End of rows: " SQLCODE " " SQLSTATE
           EXEC SQL CLOSE C1 END-EXEC
           EXEC SQL
               SELECT COUNT(*) INTO :WS-COUNT FROM SQLDEMO/CUSTOMER
           END-EXEC
           DISPLAY "Count: " WS-COUNT
           EXEC SQL SELECT NOPE INTO :WS-ID FROM SQLDEMO/CUSTOMER
           END-EXEC
           DISPLAY "Error: " SQLCODE " " SQLSTATE " " SQLERRMC
           EXEC SQL DROP TABLE SQLDEMO/CUSTOMER END-EXEC
           DISPLAY "DROP TABLE: " SQLCODE
           STOP RUN.
