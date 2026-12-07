**FREE
// expect: :4: error: the edit word has 4 digit positions; the number has 7 digits
dcl-s amount packed(7:2) inz(1);
dsply %editw(amount : '  .  ');
*inlr = *on;
