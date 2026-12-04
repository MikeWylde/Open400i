       IDENTIFICATION DIVISION.
       PROGRAM-ID. TOTAL-EXAMPLE.
      * This uses the fixed-format COBOL-85 pilot subset.
      * No IBM i APIs or runtime calls are used.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  TOTAL-AMOUNT       PIC 9(3)V99.
       01  PRINT-AMOUNT       PIC 999.99.
       PROCEDURE DIVISION.
           COMPUTE TOTAL-AMOUNT = 12.50 + 7.25
           MOVE TOTAL-AMOUNT TO PRINT-AMOUNT
           DISPLAY "TOTAL=" PRINT-AMOUNT
           STOP RUN.
