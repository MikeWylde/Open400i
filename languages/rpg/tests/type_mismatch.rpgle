**FREE
// expect: :4: error: TOTAL is a number; use %DEC() or %INT() to turn characters into a number
dcl-s total packed(5:2);
total = '12';
