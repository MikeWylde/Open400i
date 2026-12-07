/* A first C program for Open400i: CRTBNDC PGM(HELLO) SRCSTMF(hello.c),
 * then CALL HELLO PARM(your-name). */
#include <stdio.h>
#include <string.h>

static int square(int n) { return n * n; }

int main(int argc, char **argv)
{
    const char *who = argc > 1 ? argv[1] : "Open400i";
    printf("Hello, %s, from a program compiled inside Open400i!\n", who);
    for (int i = 1; i <= 5; i++) printf("  %d squared is %d\n", i, square(i));
    printf("Pi from the first 7 terms of 4(1 - 1/3 + 1/5 ...): %.5f\n", 4.0 * (1 - 1.0/3 + 1.0/5 - 1.0/7 + 1.0/9 - 1.0/11 + 1.0/13));
    return 0;
}
