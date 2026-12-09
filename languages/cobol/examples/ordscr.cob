      * An order-entry screen in COBOL on Open400i: the display file
      * DEMO/ORDSCR has the input fields ITEM (A8) and QTY (S4) and the
      * output field MSG (A32). CALL "O4SCREEN" shows it with the values
      * of the items named after each field name, puts what was typed
      * back into them and sets WS-KEY: 0 Enter, 3 F3, 12 F12.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. ORDSCR.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  WS-ITEM        PIC X(8)  VALUE SPACES.
       01  WS-QTY         PIC 9(4)  VALUE ZERO.
       01  WS-MSG         PIC X(32)
               VALUE "Type an item and a quantity.".
       01  WS-KEY         PIC 99    VALUE ZERO.
       01  WS-ORDERS      PIC 9(3)  VALUE ZERO.
       01  WS-TOTAL       PIC 9(7)  VALUE ZERO.
       01  WS-SHOW        PIC ZZZZZZ9.
       PROCEDURE DIVISION.
           PERFORM UNTIL WS-KEY = 3 OR WS-KEY = 12
               CALL "O4SCREEN" USING BY CONTENT "DEMO/ORDSCR"
                    BY CONTENT "ITEM" BY REFERENCE WS-ITEM
                    BY CONTENT "QTY"  BY REFERENCE WS-QTY
                    BY CONTENT "MSG"  BY REFERENCE WS-MSG
                    BY REFERENCE WS-KEY
               IF RETURN-CODE NOT = 0
                   DISPLAY "Screen failed: " RETURN-CODE
                   STOP RUN
               END-IF
               IF WS-KEY = 0
                   IF WS-ITEM = SPACES OR WS-QTY = 0
                       MOVE "Item and quantity are needed." TO WS-MSG
                   ELSE
                       ADD 1 TO WS-ORDERS
                       ADD WS-QTY TO WS-TOTAL
                       MOVE SPACES TO WS-MSG
                       STRING "Order taken: " DELIMITED BY SIZE
                              WS-ITEM DELIMITED BY SPACE
                              INTO WS-MSG
                       MOVE SPACES TO WS-ITEM
                       MOVE ZERO TO WS-QTY
                   END-IF
               END-IF
           END-PERFORM.
           MOVE WS-TOTAL TO WS-SHOW.
           DISPLAY "Orders: " WS-ORDERS ", items: "
                   FUNCTION TRIM(WS-SHOW).
           STOP RUN.
