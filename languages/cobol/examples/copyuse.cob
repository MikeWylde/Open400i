      * COPY books on Open400i: cobc finds CUSTREC.cpy, a stream file
      * in the same folder as the program's source.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. COPYUSE.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       COPY CUSTREC.
       01  SHOW-BALANCE      PIC -(5)9.99.
       PROCEDURE DIVISION.
           MOVE "ADA" TO CUST-NAME
           MOVE 1234.5 TO CUST-BALANCE
           MOVE CUST-BALANCE TO SHOW-BALANCE
           DISPLAY "Copybook record: " CUST-NAME SHOW-BALANCE
           STOP RUN.
