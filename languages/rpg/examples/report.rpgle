**FREE
// Report lines with %EDITW edit words.

DCL-S amount PACKED(7:2) INZ(1234.56);
DCL-S small PACKED(7:2) INZ(0.05);
DCL-S loss PACKED(7:2) INZ(-1234.56);
DCL-S when ZONED(8:0) INZ(20261207);
DCL-S phone ZONED(10:0) INZ(4021234567);
DCL-S big PACKED(7:2) INZ(12.30);

DSPLY ('[' + %EDITW(amount : '  ,   .  ') + ']');
DSPLY ('[' + %EDITW(small : '  ,  0.  ') + ']');
DSPLY ('[' + %EDITW(loss : '  ,  0.  CR') + ']');
DSPLY ('[' + %EDITW(amount : '  ,  0.  CR') + ']');
DSPLY ('[' + %EDITW(loss : '  ,  0.  -') + ']');
DSPLY ('[' + %EDITW(when : '    /  /  ') + ']');
DSPLY ('[' + %EDITW(phone : '0  &   &    ') + ']');
DSPLY ('[' + %EDITW(big : '*  ,  0.  ') + ']');
DSPLY ('[' + %EDITW(amount : '$  ,  0.  &DOLLARS') + ']');
*INLR = *ON;
