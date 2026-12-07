#ifndef _SETJMP_H
#define _SETJMP_H
typedef long jmp_buf[24];
int setjmp(jmp_buf env);
void longjmp(jmp_buf env, int value);
#endif
