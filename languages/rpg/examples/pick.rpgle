**FREE
// Picking from a list: the display file DEMO/PICKSCR shows the records of
// DEMO/PARTS (SFL 4 6 DEMO/PARTS SELECT OPT PARTKEY) with an option field
// on each row. After EXFMT, OPT holds the option typed and PARTKEY the
// first field (the part) of that row's record.
dcl-f parts extfile('DEMO/PARTS') keyed;
dcl-f pickscr workstn extfile('DEMO/PICKSCR');

chain 'BOLT' parts;
if not %found(parts);
  part = 'BOLT';   qty = 120; write parts;
  part = 'NUT';    qty = 300; write parts;
  part = 'WASHER'; qty = 7;   write parts;
endif;

msg = 'Type 5 next to a part.';
dow 1 = 1;
  exfmt pickscr;
  if *in03;
    leave;
  endif;
  if opt = '5';
    chain partkey parts;
    if %found(parts);
      msg = %trim(part) + ': ' + %char(qty) + ' in stock';
    else;
      msg = 'No part ' + partkey;
    endif;
  elseif opt <> ' ';
    msg = 'Option ' + opt + ' is not valid here.';
  else;
    msg = 'Type 5 next to a part.';
  endif;
enddo;
dsply 'Last message: ' + %trim(msg);
*inlr = *on;
return;
