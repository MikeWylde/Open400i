      * Console input in COBOL on Open400i: ACCEPT reads a line that
      * is typed at the console's "Input> " prompt.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. ASK.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  WS-NAME        PIC X(20).
       01  WS-AGE         PIC 9(3).
       01  WS-NEXT        PIC ZZ9.
       PROCEDURE DIVISION.
           DISPLAY "What is your name?".
           ACCEPT WS-NAME.
           DISPLAY "How old are you?".
           ACCEPT WS-AGE.
           COMPUTE WS-NEXT = WS-AGE + 1.
           DISPLAY "Hello " FUNCTION TRIM(WS-NAME)
                   ", next year you will be " FUNCTION TRIM(WS-NEXT) ".".
           STOP RUN.
