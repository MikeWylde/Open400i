**FREE
// The precompiler refuses WHENEVER: a program tests SQLCODE instead.
dcl-s id int(10);
exec sql WHENEVER NOT FOUND CONTINUE;
exec sql SELECT ID INTO :id FROM SQLDEMO/ORDERS;
*inlr = *on;
