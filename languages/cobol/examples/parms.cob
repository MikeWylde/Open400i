      * Program parameters: CALL PARMS PARM(Ada 42) gives this program
      * two parameters, which ACCEPT ... FROM ARGUMENT-VALUE reads in
      * turn. CALLCOB calls it the same way from COBOL.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. PARMS.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  COUNT-ARGS        PIC 9(2).
       01  ONE-ARG           PIC X(20).
       PROCEDURE DIVISION.
           ACCEPT COUNT-ARGS FROM ARGUMENT-NUMBER
           DISPLAY "Parameters: " COUNT-ARGS
           PERFORM COUNT-ARGS TIMES
               ACCEPT ONE-ARG FROM ARGUMENT-VALUE
               DISPLAY "Parameter: " FUNCTION TRIM(ONE-ARG)
           END-PERFORM
           STOP RUN.
