**FREE
// Decimal places in a record file (CRTPF DEMO/PRICES
// FIELDS(ITEM:A4 PRICE:S7.2 RATE:S3.3) KEYFLD(ITEM)): PRICE and RATE are
// declared with their places, so 12.50 is read and written as 12.50.
dcl-f prices extfile('DEMO/PRICES') keyed usage(*update : *output);

dcl-s total packed(11:2);

item = 'BOLT'; price = 12.5;  rate = 0.075; write prices;
item = 'NUT';  price = 0.04;  rate = 0.2;   write prices;

chain 'BOLT' prices;
if %found(prices);
  price = price * 1.1;
  update prices;
endif;

setll *loval prices;
read prices;
dow not %eof(prices);
  total += price * (1 + rate);
  dsply %trim(item) + ' ' + %char(price) + ' rate ' + %char(rate);
  read prices;
enddo;
dsply 'Total with rate: ' + %char(total);
*inlr = *on;
