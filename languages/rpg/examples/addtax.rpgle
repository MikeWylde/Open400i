**FREE
// ADDTAX: called by CALLTAX with an amount, a tax zone and a rate. It
// adds the zone's tax to the amount and hands back the rate it used;
// both come back to CALLTAX's variables. It calls TAXLOG in turn.

DCL-PI *N;
  amount PACKED(9:2);
  zone CHAR(1);
  rate PACKED(5:2);
END-PI;
DCL-PR taxlog EXTPGM('TAXLOG');
  line VARCHAR(30) CONST;
END-PR;
DCL-S zero INT(10);

IF %PARMS() < 3;
  DSPLY 'ADDTAX takes an amount, a zone and a rate';
  RETURN;
ENDIF;
SELECT;
WHEN zone = 'A';
  rate = 20;
WHEN zone = 'B';
  rate = 9.5;
WHEN zone = '?';
  rate = 1 / zero;
OTHER;
  rate = 0;
ENDSL;
EVAL(H) amount = amount * (100 + rate) / 100;
taxlog('zone ' + zone + ' at ' + %CHAR(rate) + '%');
*INLR = *ON;
