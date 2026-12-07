      * File status when a COBOL file does not fit its record file:
      * no such file (35), OPTIONAL and missing (05), a record length
      * other than the file's (39), and a RECORD KEY that is not the
      * file's key (39). Needs SHOP/CUST from examples/custfile.cob.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. FILESTAT.
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT NOPE ASSIGN TO "SHOP/NOPE"
               ORGANIZATION IS INDEXED
               RECORD KEY IS NOPE-ID
               FILE STATUS IS NOPE-STATUS.
           SELECT OPTIONAL MAYBE ASSIGN TO "SHOP/MAYBE"
               ORGANIZATION IS RELATIVE
               FILE STATUS IS MAYBE-STATUS.
           SELECT SHORT ASSIGN TO "SHOP/CUST"
               ORGANIZATION IS SEQUENTIAL
               FILE STATUS IS SHORT-STATUS.
           SELECT WRONGKEY ASSIGN TO "SHOP/CUST"
               ORGANIZATION IS INDEXED
               RECORD KEY IS WK-NAME
               FILE STATUS IS WK-STATUS.
       DATA DIVISION.
       FILE SECTION.
       FD  NOPE.
       01  NOPE-REC.
           05  NOPE-ID       PIC X(5).
       FD  MAYBE.
       01  MAYBE-REC         PIC X(24).
       FD  SHORT.
       01  SHORT-REC         PIC X(20).
       FD  WRONGKEY.
       01  WK-REC.
           05  WK-ID         PIC X(5).
           05  WK-NAME       PIC X(12).
           05  WK-BAL        PIC 9(7).
       WORKING-STORAGE SECTION.
       01  NOPE-STATUS       PIC XX.
       01  MAYBE-STATUS      PIC XX.
       01  SHORT-STATUS      PIC XX.
       01  WK-STATUS         PIC XX.
       PROCEDURE DIVISION.
           OPEN INPUT NOPE
           DISPLAY "No such file: " NOPE-STATUS
           OPEN INPUT MAYBE
           DISPLAY "Optional, missing: " MAYBE-STATUS
           READ MAYBE NEXT RECORD
           DISPLAY "Read it: " MAYBE-STATUS
           CLOSE MAYBE
           OPEN INPUT SHORT
           DISPLAY "Record length 20: " SHORT-STATUS
           OPEN INPUT WRONGKEY
           DISPLAY "Key not the file's: " WK-STATUS
           STOP RUN.
