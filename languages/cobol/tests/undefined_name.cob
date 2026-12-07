      * Must fail: NOWHERE is not defined, so cobc stops and
      * CRTBNDCBL reports that the compile failed (no program made).
       IDENTIFICATION DIVISION.
       PROGRAM-ID. UNDEF.
       PROCEDURE DIVISION.
           MOVE 1 TO NOWHERE
           STOP RUN.
