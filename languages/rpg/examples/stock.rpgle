**FREE
// Record-file operations on DEMO/STOCK (CRTPF DEMO/STOCK
// FIELDS(ITEM:A6 QTY:S4 PRICE:S7 NOTE:A10) KEYFLD(ITEM)); PRICE is in cents.
dcl-f stock extfile('DEMO/STOCK') keyed usage(*update : *output : *delete);

dcl-s value packed(11:2);
dcl-s count int(10);

// Add four items.
item = 'BOLT';   qty = 120; price = 15;   note = 'hex head';   write stock;
item = 'NUT';    qty = 300; price = 4;    note = 'M6';         write stock;
item = 'ANVIL';  qty = 2;   price = 8999; note = 'heavy';      write stock;
item = 'WASHER'; qty = 0;   price = 2;    note = 'zinc';       write stock;

monitor;
  item = 'NUT'; write stock;
on-error;
  dsply 'Duplicate key refused: ' + %error();
endmon;

// Change one record found by key.
chain 'BOLT' stock;
if %found(stock);
  qty -= 20;
  note = 'sold 20';
  update stock;
endif;

chain 'SCREW' stock;
if not %found(stock);
  dsply 'No SCREW in stock';
endif;

// Remove the empty ones while reading in key order.
setll *start stock;
read stock;
dow not %eof(stock);
  if qty = 0;
    delete stock;
    dsply 'Deleted ' + %trim(item);
  endif;
  read stock;
enddo;

// List what is left with its value.
setll *loval stock;
read stock;
dow not %eof(stock);
  count += 1;
  value += qty * price / 100;
  dsply %subst(item + '      ' : 1 : 6) + ' ' + %char(qty) + ' x ' + %char(%dec(price / 100 : 9 : 2)) + ' ' + %trim(note);
  read stock;
enddo;
dsply %char(count) + ' items worth ' + %char(value);

setll 'BOM' stock;
read stock;
dsply 'First item from BOM on: ' + %trim(item);
*inlr = *on;
