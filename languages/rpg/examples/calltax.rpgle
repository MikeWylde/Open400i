**FREE
// CALLTAX: calls program ADDTAX, which calls TAXLOG. The variables passed
// get back the values the called program left in its parameters.

DCL-PR addtax EXTPGM('ADDTAX');
  amount PACKED(9:2);
  zone CHAR(1) CONST;
  rate PACKED(5:2);
END-PR;
DCL-PR missing EXTPGM('NOSUCHPGM');
END-PR;
DCL-S total PACKED(9:2) INZ(100);
DCL-S rate PACKED(5:2);

addtax(total : 'A' : rate);
DSPLY ('Zone A: ' + %CHAR(total) + ' at ' + %CHAR(rate) + '%');
total = 250.50;
CALLP addtax(total : 'B' : rate);
DSPLY ('Zone B: ' + %CHAR(total) + ' at ' + %CHAR(rate) + '%');
MONITOR;
  addtax(total : '?' : rate);
ON-ERROR;
  DSPLY ('ADDTAX failed: ' + %ERROR() + ', total still ' + %CHAR(total));
ENDMON;
MONITOR;
  missing();
ON-ERROR;
  DSPLY ('Not called: ' + %ERROR());
ENDMON;
*INLR = *ON;
