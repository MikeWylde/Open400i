      * Indexed, relative and sequential COBOL files on Open400i
      * record files. SHOP/CUST is a keyed physical file (key: ID) and
      * SHOP/CUSTNAME a logical file over it (key: NAME), made with
      *   CRTPF SHOP/CUST FIELDS(ID:A5 NAME:A12 BAL:S7) KEYFLD(ID)
      *   CRTLF SHOP/CUSTNAME PFILE(SHOP/CUST) KEYFLD(NAME)
       IDENTIFICATION DIVISION.
       PROGRAM-ID. CUSTFILE.
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT CUST ASSIGN TO "SHOP/CUST"
               ORGANIZATION IS INDEXED
               ACCESS MODE IS DYNAMIC
               RECORD KEY IS CUST-ID
               FILE STATUS IS CUST-STATUS.
           SELECT BYNAME ASSIGN TO "SHOP/CUSTNAME"
               ORGANIZATION IS INDEXED
               ACCESS MODE IS DYNAMIC
               RECORD KEY IS BN-NAME
               FILE STATUS IS BN-STATUS.
           SELECT BYRRN ASSIGN TO "SHOP/CUST"
               ORGANIZATION IS RELATIVE
               ACCESS MODE IS DYNAMIC
               RELATIVE KEY IS RR-KEY
               FILE STATUS IS RR-STATUS.
           SELECT INORDER ASSIGN TO "SHOP/CUST"
               ORGANIZATION IS SEQUENTIAL
               FILE STATUS IS SQ-STATUS.
       DATA DIVISION.
       FILE SECTION.
       FD  CUST.
       01  CUST-REC.
           05  CUST-ID       PIC X(5).
           05  CUST-NAME     PIC X(12).
           05  CUST-BAL      PIC 9(7).
       FD  BYNAME.
       01  BN-REC.
           05  BN-ID         PIC X(5).
           05  BN-NAME       PIC X(12).
           05  BN-BAL        PIC 9(7).
       FD  BYRRN.
       01  RR-REC            PIC X(24).
       FD  INORDER.
       01  SQ-REC            PIC X(24).
       WORKING-STORAGE SECTION.
       01  CUST-STATUS       PIC XX.
       01  BN-STATUS         PIC XX.
       01  RR-STATUS         PIC XX.
       01  SQ-STATUS         PIC XX.
       01  RR-KEY            PIC 9(4).
       01  SHOW-BAL          PIC Z(6)9.
       PROCEDURE DIVISION.
           OPEN I-O CUST
           DISPLAY "OPEN I-O: " CUST-STATUS
           MOVE "C0003Grace       0000300" TO CUST-REC
           WRITE CUST-REC
           MOVE "C0001Ada         0000100" TO CUST-REC
           WRITE CUST-REC
           MOVE "C0002Linus       0000200" TO CUST-REC
           WRITE CUST-REC
           MOVE "C0004Barbara     0000050" TO CUST-REC
           WRITE CUST-REC
           DISPLAY "WRITE: " CUST-STATUS
           MOVE "C0002Again       0000001" TO CUST-REC
           WRITE CUST-REC
           DISPLAY "WRITE same key: " CUST-STATUS
           MOVE "C0002" TO CUST-ID
           READ CUST
           DISPLAY "READ C0002: " CUST-STATUS " " CUST-NAME
           MOVE "C0009" TO CUST-ID
           READ CUST
               INVALID KEY
                   DISPLAY "READ C0009: invalid key " CUST-STATUS
           END-READ
           MOVE "C0002" TO CUST-ID
           START CUST KEY IS NOT LESS THAN CUST-ID
           PERFORM UNTIL CUST-STATUS NOT = "00"
               READ CUST NEXT RECORD
                   AT END CONTINUE
                   NOT AT END
                       MOVE CUST-BAL TO SHOW-BAL
                       DISPLAY "Next: " CUST-ID " " CUST-NAME SHOW-BAL
               END-READ
           END-PERFORM
           DISPLAY "End of file: " CUST-STATUS
           MOVE "C0001" TO CUST-ID
           READ CUST
           ADD 25 TO CUST-BAL
           REWRITE CUST-REC
           DISPLAY "REWRITE: " CUST-STATUS
           MOVE "C0004" TO CUST-ID
           DELETE CUST
           DISPLAY "DELETE: " CUST-STATUS
           DELETE CUST
           DISPLAY "DELETE again: " CUST-STATUS
           MOVE HIGH-VALUES TO CUST-ID
           START CUST KEY IS LESS THAN CUST-ID
           READ CUST PREVIOUS RECORD
           DISPLAY "Last: " CUST-ID " " CUST-STATUS
           READ CUST PREVIOUS RECORD
           DISPLAY "Before it: " CUST-ID " " CUST-STATUS
           CLOSE CUST

           OPEN INPUT BYNAME
           DISPLAY "By name, through the logical file:"
           MOVE LOW-VALUES TO BN-NAME
           START BYNAME KEY IS GREATER THAN BN-NAME
           PERFORM UNTIL BN-STATUS NOT = "00"
               READ BYNAME NEXT RECORD
                   AT END CONTINUE
                   NOT AT END
                       MOVE BN-BAL TO SHOW-BAL
                       DISPLAY "  " BN-NAME BN-ID SHOW-BAL
               END-READ
           END-PERFORM
           MOVE "Li" TO BN-NAME
           START BYNAME KEY IS EQUAL TO BN-NAME(1:2)
           READ BYNAME NEXT RECORD
           DISPLAY "Name starting Li: " BN-NAME " " BN-STATUS
           MOVE "Grace" TO BN-NAME
           READ BYNAME
           DISPLAY "READ Grace by name: " BN-ID " " BN-STATUS
           CLOSE BYNAME

           OPEN I-O BYRRN
           MOVE 2 TO RR-KEY
           READ BYRRN
           DISPLAY "RRN 2: " RR-REC " " RR-STATUS
           MOVE 4 TO RR-KEY
           READ BYRRN
               INVALID KEY DISPLAY "RRN 4: deleted, " RR-STATUS
           END-READ
           MOVE 6 TO RR-KEY
           MOVE "C0005Edsger      0000500" TO RR-REC
           WRITE RR-REC
           DISPLAY "WRITE RRN 6: " RR-STATUS
           MOVE 5 TO RR-KEY
           WRITE RR-REC
           DISPLAY "WRITE RRN 5: " RR-STATUS
           CLOSE BYRRN

           OPEN INPUT INORDER
           PERFORM UNTIL SQ-STATUS NOT = "00"
               READ INORDER
                   AT END CONTINUE
                   NOT AT END DISPLAY "Arrival order: " SQ-REC
               END-READ
           END-PERFORM
           CLOSE INORDER

           OPEN INPUT CUST
           CLOSE CUST
           STOP RUN.
