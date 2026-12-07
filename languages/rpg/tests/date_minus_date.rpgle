**FREE
// expect: :5: error: use %DIFF(later : earlier : *DAYS) for the days between two dates
dcl-s a date inz(d'2026-12-07');
dcl-s n int(10);
n = a - d'2026-01-01';
*inlr = *on;
