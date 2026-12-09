**FREE
// DUMP shows the program's variables while it runs: a help for finding
// mistakes. An error that no MONITOR catches shows the same list.
dcl-s customer char(12) inz('Ada');
dcl-s balance packed(7:2) inz(125.5);
dcl-s note varchar(20) inz('first order');
dcl-s counts int(10) dim(3);
dcl-s done ind;

counts(1) = 4;
counts(2) = 7;
*in12 = *on;
dump;
balance -= 25.25;
done = *on;
dump(a);
dsply 'Balance now ' + %char(balance);
*inlr = *on;
return;
