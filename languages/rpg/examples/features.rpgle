**FREE
// A tour of smaller language features; the expected output is in
// features.expected.
dcl-ds point qualified;
  x packed(5:1);
  y packed(5:1);
end-ds;
dcl-ds other likeds(point);
dcl-ds address;
  street char(20) inz('1 Main Street');
  zip char(5) inz('12345');
end-ds;
dcl-s text char(12) inz('abcdefghijkl');
dcl-s v varchar(30);
dcl-s n packed(7:2);
dcl-s r packed(5:0);
dcl-s list int(10) dim(3);
dcl-s flag ind;
dcl-s i int(10);
dcl-s quote char(10) inz('It''s here');

point.x = 1.5;
point.y = -2.25;
other = point;
dsply 'other: ' + %char(other.x) + ',' + %char(other.y);
dsply 'address: ' + %trimr(street) + ' ' + zip;

%subst(text : 3 : 4) = 'XY';
dsply 'subst: ' + text;
v = 'abc';
v = v + '-' + v;
dsply 'varchar: ' + v + ' len ' + %char(%len(v));
swap(v);
dsply 'swapped: ' + v;

n = -0.5;
dsply 'negative: ' + %char(n) + ' ' + %char(n * 3);
eval(h) r = 2.5;
dsply 'rounded: ' + %char(r);
r = 2.5;
dsply 'cut: ' + %char(r);
eval(h) r = -7 / 2;
dsply 'round div: ' + %char(r) + ' rem ' + %char(%rem(-7 : 2)) + ' div ' + %char(%div(17 : 5));
dsply 'power: ' + %char(1.5 ** 3) + ' abs ' + %char(%abs(-4.20));

list(1) = 7; list(2) = 8; list(3) = 9;
clear list;
dsply 'cleared: ' + %char(list(1) + list(2) + list(3));
flag = list(2) = 0;
if flag and not (text = *blanks);
  dsply 'flag on';
endif;
text = *blanks;
if text = *blanks and text = '';
  dsply 'blank text';
endif;
dsply quote;

i = 0;
dou i >= 3;
  i += 1;
  monitor;
    if i = 2;
      leave;
    endif;
  on-error;
  endmon;
enddo;
dsply 'dou stopped at ' + %char(i);

select;
  when i = 1;
    dsply 'one';
  when i = 2;
    dsply 'two';
endsl;

monitor;
  n = %dec('12x' : 7 : 2);
on-error;
  dsply 'not a number: ' + %error();
endmon;
n = %dec(' -3.75 ' : 7 : 2) + %int('40');
dsply 'converted: ' + %char(n);
dsply 'compare: ' + %char('abc' < 'abd') + %char('b' > 'abc') + %char(1.0 = 1);
dsply 'scan from 3: ' + %char(%scan('a' : 'banana' : 3));

// Edited numbers for reports, and more string built-ins.
n = -12345.67;
dsply '[' + %editc(n : '1') + '][' + %editc(n : 'J') + '][' + %editc(n : 'A') + '][' + %editc(n : 'N') + ']';
r = 0;
dsply '[' + %editc(r : '1') + '][' + %editc(r : '2') + '][' + %editc(n : 'X') + '][' + %editc(n : 'Z') + ']';
dsply 'check: ' + %char(%check('0123456789' : '12a4')) + ' ' + %char(%checkr(' ' : 'abc  '))
      + ' ' + %scanrpl('l' : 'L' : 'hello world');
dsply 'max/min: ' + %char(%max(3 : 7.5 : -2)) + ' ' + %char(%min(3 : 7.5 : -2)) + ' size ' + %char(%size(n));
return;

dcl-proc swap;
  dcl-pi *n;
    s varchar(30);
  end-pi;
  dcl-s half int(10);
  half = %len(s) / 2;
  s = %subst(s : half + 1) + %subst(s : 1 : half);
end-proc;
