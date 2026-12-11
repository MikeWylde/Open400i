      * Finding a mistake in COBOL on Open400i: compiled with
      * CRTBNDCBL ... DEBUG(*YES), a subscript past the end of the table
      * stops the program with the source line and a dump of its data.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. DBGTEST.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  WS-PRICES.
           05  WS-PRICE   PIC 9(3) OCCURS 3 TIMES.
       01  WS-I           PIC 9(2) VALUE ZERO.
       01  WS-TOTAL       PIC 9(5) VALUE ZERO.
       PROCEDURE DIVISION.
           MOVE 10 TO WS-PRICE(1).
           MOVE 20 TO WS-PRICE(2).
           MOVE 30 TO WS-PRICE(3).
           PERFORM VARYING WS-I FROM 1 BY 1 UNTIL WS-I > 4
               ADD WS-PRICE(WS-I) TO WS-TOTAL
           END-PERFORM.
           DISPLAY "Total: " WS-TOTAL.
           STOP RUN.
