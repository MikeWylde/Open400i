**FREE
// Program parameters: CALL GREET PARM(Ada 3) greets Ada three times.
dcl-pi *n;
  who char(10);
  times packed(2:0);
end-pi;

dcl-s i int(10);

if %parms() = 0;
  who = 'world';
  times = 1;
endif;
for i = 1 to times;
  dsply 'Hello, ' + %trim(who) + '! (' + %char(i) + ' of ' + %char(times) + ')';
endfor;
return;
