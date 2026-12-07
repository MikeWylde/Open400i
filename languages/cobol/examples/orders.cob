      * Orders: a table, a sequential file written and read back,
      * STRING, INSPECT, intrinsic functions and packed decimal.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. ORDERS.
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT ORDER-FILE ASSIGN TO "orders.dat"
               ORGANIZATION IS LINE SEQUENTIAL
               FILE STATUS IS WS-STATUS.
       DATA DIVISION.
       FILE SECTION.
       FD ORDER-FILE.
       01 ORDER-LINE.
          05 OL-ITEM       PIC X(12).
          05 OL-QTY        PIC 9(4).
          05 OL-PRICE      PIC 9(5)V99.
       WORKING-STORAGE SECTION.
       01 WS-STATUS        PIC XX.
       01 WS-EOF           PIC X VALUE "N".
       01 WS-I             PIC 9(2) COMP.
       01 WS-ITEMS.
          05 FILLER PIC X(23) VALUE "DISKETTE    00100000250".
          05 FILLER PIC X(23) VALUE "TERMINAL    00020125000".
          05 FILLER PIC X(23) VALUE "PRINTER RIB 00050000399".
       01 WS-TABLE REDEFINES WS-ITEMS.
          05 WS-ENTRY OCCURS 3 TIMES.
             10 WS-ITEM    PIC X(12).
             10 WS-QTY     PIC 9(4).
             10 WS-PRICE   PIC 9(5)V99.
       01 WS-LINE-TOTAL    PIC S9(9)V99 COMP-3.
       01 WS-GRAND-TOTAL   PIC S9(9)V99 COMP-3 VALUE 0.
       01 WS-SHOW          PIC $$$,$$$,$$9.99.
       01 WS-COUNT         PIC 9(3) VALUE 0.
       01 WS-TEXT          PIC X(40).
       01 WS-SPACES        PIC 9(3) VALUE 0.
       PROCEDURE DIVISION.
       MAIN-PARA.
           OPEN OUTPUT ORDER-FILE
           PERFORM VARYING WS-I FROM 1 BY 1 UNTIL WS-I > 3
               MOVE WS-ITEM (WS-I) TO OL-ITEM
               MOVE WS-QTY (WS-I) TO OL-QTY
               MOVE WS-PRICE (WS-I) TO OL-PRICE
               WRITE ORDER-LINE
           END-PERFORM
           CLOSE ORDER-FILE
           DISPLAY "Wrote orders.dat, status " WS-STATUS
           OPEN INPUT ORDER-FILE
           PERFORM UNTIL WS-EOF = "Y"
               READ ORDER-FILE
                   AT END MOVE "Y" TO WS-EOF
                   NOT AT END PERFORM SHOW-LINE
               END-READ
           END-PERFORM
           CLOSE ORDER-FILE
           MOVE WS-GRAND-TOTAL TO WS-SHOW
           DISPLAY "Orders read: " WS-COUNT "  grand total: " WS-SHOW
           MOVE SPACES TO WS-TEXT
           STRING "Open400i" DELIMITED BY SIZE
                  " runs " DELIMITED BY SIZE
                  "COBOL" DELIMITED BY SIZE
                  INTO WS-TEXT
           INSPECT WS-TEXT TALLYING WS-SPACES FOR ALL SPACES
           DISPLAY FUNCTION UPPER-CASE (WS-TEXT (1:20))
           DISPLAY "Length " FUNCTION LENGTH (FUNCTION TRIM (WS-TEXT))
                   ", spaces " WS-SPACES
           DISPLAY "Square root of 2: " FUNCTION SQRT (2)
           STOP RUN.
       SHOW-LINE.
           ADD 1 TO WS-COUNT
           COMPUTE WS-LINE-TOTAL = OL-QTY * OL-PRICE
           ADD WS-LINE-TOTAL TO WS-GRAND-TOTAL
           MOVE WS-LINE-TOTAL TO WS-SHOW
           DISPLAY OL-ITEM " x" OL-QTY " = " WS-SHOW.
