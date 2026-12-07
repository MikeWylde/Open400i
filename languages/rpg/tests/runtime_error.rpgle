**FREE
// A runtime error that no MONITOR catches ends the program (status 2).
dcl-s small packed(3:0);
dcl-s i int(10);
dsply 'before';
for i = 1 to 3;
  small = small * 10 + 400;
endfor;
dsply 'never';
