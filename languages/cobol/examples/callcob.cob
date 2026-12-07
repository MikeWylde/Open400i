      * CALL of other Open400i programs from COBOL. ADDTAX is an RPG
      * program (languages/rpg/examples/addtax.rpgle): it changes the
      * amount and the rate, and both changes come back here. PARMS is
      * a COBOL program that gets WHO and AGE as its parameters. A name
      * with no program behind it raises ON EXCEPTION.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. CALLCOB.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  AMOUNT   PIC S9(7)V99 VALUE 100.
       01  ZONE     PIC X VALUE "A".
       01  RATE     PIC S9(3)V99 VALUE 0.
       01  SHOWN    PIC -(6)9.99.
       01  WHO      PIC X(10) VALUE "Ada".
       01  AGE      PIC 9(3) VALUE 42.
       PROCEDURE DIVISION.
           CALL "ADDTAX" USING AMOUNT ZONE RATE
           MOVE AMOUNT TO SHOWN
           DISPLAY "After ADDTAX, amount:" SHOWN
           MOVE RATE TO SHOWN
           DISPLAY "Rate used:" SHOWN
           DISPLAY "Return code: " RETURN-CODE
           CALL "PARMS" USING WHO AGE
           CALL "NOSUCH"
               ON EXCEPTION DISPLAY "NOSUCH is not a program"
           END-CALL
           STOP RUN.
