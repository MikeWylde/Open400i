**FREE
// The first Open400i RPG program: a greeting and a little arithmetic.
dcl-s name varchar(20) inz('Open400i');
dcl-s count packed(3:0);
dcl-s total packed(7:2) inz(0);

dsply 'Hello from RPG on ' + name;
for count = 1 to 5;
  total += count * 1.25;
endfor;
dsply 'Total: ' + %char(total);
*inlr = *on;
return;
