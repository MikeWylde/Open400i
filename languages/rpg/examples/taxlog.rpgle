**FREE
// TAXLOG: called by ADDTAX (itself called by CALLTAX) with one line.

DCL-PI *N;
  line VARCHAR(30);
END-PI;

IF %PARMS() = 1;
  DSPLY ('TAXLOG: ' + line);
ELSE;
  DSPLY 'TAXLOG takes one line';
ENDIF;
*INLR = *ON;
