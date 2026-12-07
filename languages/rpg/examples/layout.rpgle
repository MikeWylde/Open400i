**FREE
// Data structures laid out byte by byte: POS, OVERLAY and LEN.

DCL-DS when;
  iso CHAR(10);
  year CHAR(4) OVERLAY(iso);
  month CHAR(2) OVERLAY(iso:6);
  day CHAR(2) OVERLAY(iso:9);
END-DS;

DCL-DS rec QUALIFIED LEN(24);
  code CHAR(3) POS(1);
  qty ZONED(5:0) POS(4);
  price PACKED(7:2) POS(9);
  count INT(10) POS(13);
  note CHAR(6);
END-DS;

DCL-S raw CHAR(24);

iso = '2026-12-07';
DSPLY ('Year ' + year + ', month ' + month + ', day ' + day);

month = '01';
DSPLY ('Changed month: ' + iso);

rec.code = 'ABC';
rec.qty = -42;
rec.price = 1234.56;
rec.count = 258;
rec.note = 'notes';
DSPLY ('Size of rec: ' + %CHAR(%SIZE(rec)));
DSPLY ('Zoned bytes: ' + %SUBST(rec:4:5));

raw = rec;
rec.qty = 7;
DSPLY ('Changed qty: ' + %CHAR(rec.qty));
rec = raw;
DSPLY ('Copied back: ' + %CHAR(rec.qty));

rec.qty += 50;
DSPLY ('Qty now ' + %CHAR(rec.qty) + ', price ' + %CHAR(rec.price * 2));
DSPLY ('Count ' + %CHAR(rec.count) + ', note ' + %TRIM(rec.note));

CLEAR rec;
DSPLY ('After CLEAR: qty ' + %CHAR(rec.qty) + ', code [' + rec.code + ']');
*INLR = *ON;
