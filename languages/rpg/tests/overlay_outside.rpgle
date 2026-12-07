**FREE
// expect: :5: error: PART does not fit inside WHOLE
DCL-DS d;
  whole CHAR(4);
  part CHAR(3) OVERLAY(whole:3);
END-DS;
