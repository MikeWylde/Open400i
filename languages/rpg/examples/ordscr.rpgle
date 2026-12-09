**FREE
// An order-entry screen: the display file DEMO/ORDSCR has the input fields
// ITEM (A8) and QTY (S4) and the output field MSG (A32), which become
// variables here. EXFMT shows it and waits; F3 sets *IN03.
dcl-f ordscr workstn extfile('DEMO/ORDSCR');
dcl-s orders packed(3:0);
dcl-s total packed(7:0);

msg = 'Type an item and a quantity.';
dow 1 = 1;
  exfmt ordscr;
  if *in03;
    leave;
  endif;
  if item = *blanks or qty <= 0;
    msg = 'Item and quantity are needed.';
    iter;
  endif;
  orders += 1;
  total += qty;
  msg = 'Order taken: ' + %trim(item);
  item = *blanks;
  qty = 0;
enddo;
dsply 'Orders: ' + %char(orders) + ', items: ' + %char(total);
*inlr = *on;
return;
