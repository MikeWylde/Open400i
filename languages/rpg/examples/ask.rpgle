**FREE
// Console input: DSPLY with a response variable asks a question and waits
// for a line typed on the console.
dcl-s name char(20);
dcl-s qty packed(5:0);
dcl-s again varchar(3);

dsply 'What is your name?' '' name;
dsply 'How many tickets?' '' qty;
dsply 'Hello ' + %trim(name) + ', ' + %char(qty) + ' tickets cost ' + %char(qty * 12.50);
dow 1 = 1;
  dsply 'Order more (yes/no)?' '' again;
  if %upper(again) <> 'YES';
    leave;
  endif;
  qty += 1;
enddo;
dsply 'Final count: ' + %char(qty);
return;
