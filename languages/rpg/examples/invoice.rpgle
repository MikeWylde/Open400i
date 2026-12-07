**FREE
// Procedures, arrays, a data structure, SELECT, MONITOR and built-ins.
ctl-opt dftactgrp(*no);

dcl-c TAX_RATE 0.19;
dcl-s items char(12) dim(4);
dcl-s prices packed(7:2) dim(4);
dcl-s qty int(10) dim(4);
dcl-s i int(10);
dcl-s subtotal packed(9:2);
dcl-s line varchar(60);
dcl-s avg packed(9:4);

dcl-ds customer qualified;
  id zoned(5:0) inz(42);
  name char(20) inz('Ada Lovelace');
  city char(15);
end-ds;

items(1) = 'Keyboard';  prices(1) = 49.90;  qty(1) = 2;
items(2) = 'Monitor';   prices(2) = 189.00; qty(2) = 1;
items(3) = 'Cable';     prices(3) = 4.75;   qty(3) = 6;
items(4) = 'Mouse';     prices(4) = 19.99;  qty(4) = 3;
customer.city = 'London';

dsply 'Invoice for ' + %trim(customer.name) + ' (' + %char(customer.id) + '), ' + %trimr(customer.city);
for i = 1 to %elem(items);
  line = %trimr(items(i)) + ' x' + %char(qty(i)) + ' = ' + %char(lineTotal(prices(i) : qty(i)));
  dsply line;
  subtotal += lineTotal(prices(i) : qty(i));
endfor;
dsply 'Subtotal: ' + %char(subtotal);
dsply 'Tax: ' + %char(%dech(subtotal * TAX_RATE : 9 : 2));
dsply 'Grand total: ' + %char(subtotal + %dech(subtotal * TAX_RATE : 9 : 2));
avg = subtotal / %elem(items);
dsply 'Average line: ' + %char(avg);
dsply 'Cable is item ' + %char(%lookup('Cable' : items));
dsply 'Rank: ' + rank(subtotal);
dsply 'Upper: ' + %upper(%trim(customer.name)) + ' / ' + %xlate('ae' : 'AE' : 'banana bread');
dsply 'Scan: ' + %char(%scan('Love' : customer.name)) + ' subst: ' + %subst(customer.name : 5 : 8);
dsply 'Replace: ' + %replace('RPG' : 'Hello COBOL world' : 7 : 5);

monitor;
  i = 0;
  subtotal = subtotal / i;
  dsply 'never shown';
on-error;
  dsply 'Caught: division by zero (' + %error() + ')';
endmon;

monitor;
  i = 5;
  dsply items(i);
on-error;
  dsply 'Caught: index ' + %char(i) + ' is outside the array';
endmon;

i = 10;
dow i > 0;
  i -= 3;
  if i = 4;
    iter;
  elseif i < 2;
    leave;
  endif;
  dsply 'countdown ' + %char(i);
enddo;

exsr showFact;
return;

begsr showFact;
  dsply '10! = ' + %char(factorial(10));
endsr;

dcl-proc lineTotal;
  dcl-pi *n packed(9:2);
    price packed(7:2) const;
    count int(10) value;
  end-pi;
  return price * count;
end-proc;

dcl-proc rank;
  dcl-pi *n varchar(10);
    amount packed(9:2) const;
  end-pi;
  select;
    when amount > 1000;
      return 'large';
    when amount > 100;
      return 'medium';
    other;
      return 'small';
  endsl;
end-proc;

dcl-proc factorial;
  dcl-pi *n int(20);
    n int(10) value;
  end-pi;
  if n <= 1;
    return 1;
  endif;
  return n * factorial(n - 1);
end-proc;
