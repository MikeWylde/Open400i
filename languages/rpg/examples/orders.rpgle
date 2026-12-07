**FREE
// Keyed access on record files: SHOP/ORDERS (key CUST, then ID), the
// logical file SHOP/BYAMT over it (largest AMOUNT first, then ID) and
// SHOP/NOTES (no key: arrival order, record numbers). Made with
//   CRTPF SHOP/ORDERS FIELDS(ID:S4 CUST:A6 AMOUNT:S7) KEYFLD(CUST ID)
//   CRTLF SHOP/BYAMT PFILE(SHOP/ORDERS) KEYFLD(AMOUNT *DESCEND ID)
//   CRTPF SHOP/NOTES FIELDS(NOTE:A20)
dcl-f orders extfile('SHOP/ORDERS') keyed usage(*update : *output : *delete);
dcl-f byamt extfile('SHOP/BYAMT') keyed usage(*input : *output);
dcl-f notes extfile('SHOP/NOTES') usage(*input : *output);

dcl-s total packed(9:0);

// Five orders from three customers.
id = 1; cust = 'ADA'; amount = 1500; write orders;
id = 2; cust = 'BOB'; amount = 250;  write orders;
id = 3; cust = 'ADA'; amount = 990;  write orders;
id = 4; cust = 'CY';  amount = 990;  write orders;
id = 5; cust = 'ADA'; amount = 40;   write orders;

// All of one customer's orders: SETLL with the first key field only,
// then READE while the key still starts with it.
setll 'ADA' orders;
if %equal(orders);
  dsply 'ADA has orders';
endif;
reade 'ADA' orders;
dow not %eof(orders);
  total += amount;
  dsply 'ADA order ' + %char(id) + ': ' + %char(amount);
  reade 'ADA' orders;
enddo;
dsply 'ADA total: ' + %char(total);

setll 'ADAM' orders;
if not %equal(orders);
  read orders;
  dsply 'No ADAM; next: ' + %trim(cust) + ' ' + %char(id);
endif;

// Backwards: SETGT past ADA's orders, then READPE and READP.
setgt 'ADA' orders;
readpe 'ADA' orders;
dsply 'Last ADA order: ' + %char(id);
readp orders;
dsply 'Before it: ' + %char(id);

// CHAIN with the whole key, and with part of it.
chain ('BOB' : 2) orders;
if %found(orders);
  amount += 50;
  update orders;
  dsply 'BOB order 2 now ' + %char(amount);
endif;
chain 'CY' orders;
dsply 'First CY order: ' + %char(id);

// Largest amounts first, through the logical file.
setll *start byamt;
read byamt;
dow not %eof(byamt);
  dsply 'By amount: ' + %char(amount) + ' ' + %trim(cust) + ' ' + %char(id);
  read byamt;
enddo;
setll 990 byamt;
reade 990 byamt;
dow not %eof(byamt);
  dsply 'Amount 990: order ' + %char(id);
  reade 990 byamt;
enddo;

// A write through the logical file still keeps the physical key unique.
monitor;
  id = 2; cust = 'BOB'; amount = 1;
  write byamt;
on-error;
  dsply 'Through BYAMT: ' + %error();
endmon;

delete ('ADA' : 5) orders;
chain ('ADA' : 5) orders;
if not %found(orders);
  dsply 'Order 5 deleted';
endif;

// A file without a key: record numbers.
note = 'first note';  write notes;
note = 'second note'; write notes;
note = 'third note';  write notes;
chain 2 notes;
dsply 'Note 2: ' + %trim(note);
chain 9 notes;
if not %found(notes);
  dsply 'No note 9';
endif;
setgt 2 notes;
read notes;
dsply 'After 2: ' + %trim(note);
setll *end notes;
readp notes;
dsply 'Last note: ' + %trim(note);
readp notes;
dsply 'Before it: ' + %trim(note);
*inlr = *on;
