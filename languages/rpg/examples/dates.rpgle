**FREE
// Dates: a DATE type, date literals, durations and the date built-ins.

DCL-S start DATE INZ(D'2026-01-31');
DCL-S due DATE;
DCL-S leap DATE INZ(D'2024-02-29');
DCL-S days INT(10);
DCL-S stamp ZONED(8:0);
DCL-DS invoice QUALIFIED;
  number ZONED(5:0) INZ(42);
  issued DATE INZ(D'2026-12-07');
END-DS;
DCL-C NAMES 'MonTueWedThuFriSatSun';

DSPLY ('Unset date: ' + %CHAR(due));
due = start + %MONTHS(1);
DSPLY ('One month after 2026-01-31: ' + %CHAR(due));
DSPLY ('A year after 2024-02-29: ' + %CHAR(leap + %YEARS(1)));
due = invoice.issued + %DAYS(30);
DSPLY ('Invoice ' + %CHAR(invoice.number) + ' is due ' + %CHAR(due : *EUR));
days = %DIFF(due : invoice.issued : *DAYS);
DSPLY ('Days to pay: ' + %CHAR(days));
DSPLY ('Months from 2024-02-29: ' + %CHAR(%DIFF(invoice.issued : leap : *MONTHS)));
DSPLY ('Whole years: ' + %CHAR(%DIFF(invoice.issued : leap : *YEARS)));
DSPLY ('Formats: ' + %CHAR(due : *USA) + ' ' + %CHAR(due : *YMD) + ' ' + %CHAR(due : *DMY));
DSPLY ('Year ' + %CHAR(%SUBDT(due : *YEARS)) + ' month ' + %CHAR(%SUBDT(due : *MONTHS)) +
       ' day ' + %CHAR(%SUBDT(due : *DAYS)));
due = %DATE('12/25/2026' : *USA);
stamp = %DEC(due);
DSPLY ('From *USA text: ' + %CHAR(due) + ', as a number ' + %CHAR(stamp));
due = %DATE(20270101) - %DAYS(1);
DSPLY ('The day before 2027-01-01: ' + %CHAR(due));
DSPLY ('2026-12-07 is a ' + %SUBST(NAMES : %REM(%DIFF(invoice.issued : D'2001-01-01' : *DAYS) : 7) * 3 + 1 : 3));
IF invoice.issued > start AND due >= D'2026-12-31';
  DSPLY 'Dates compare in time order';
ENDIF;
IF %DATE() > D'2026-01-01';
  DSPLY 'The clock is past 2026-01-01';
ENDIF;
DSPLY ('Next day: ' + %CHAR(next_day(D'2028-02-28')));
MONITOR;
  due = %DATE('2026-02-30');
ON-ERROR;
  DSPLY ('Not a date: ' + %ERROR());
ENDMON;
*INLR = *ON;

DCL-PROC next_day;
  DCL-PI *N DATE;
    day DATE VALUE;
  END-PI;
  RETURN day + %DAYS(1);
END-PROC;
