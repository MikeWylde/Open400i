**FREE
// expect: :6: error: calling program ADDTAX is a statement of its own
dcl-pr addtax extpgm('ADDTAX');
end-pr;
dcl-s n int(10);
n = addtax();
*inlr = *on;
