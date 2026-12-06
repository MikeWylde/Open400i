/*
 * Prints the parameters it was called with (CALL parms PARM(...)) as
 * "parm N: [text]" and then "N parameter(s)". Exits with the count, so a
 * script can also see it in the job's exit status. Its result (SET_RESULT,
 * for CALL ... RTNVAL(&var)) is "N:" followed by the first parameter, after
 * checking that a result longer than 32 bytes is refused.
 */
#include "open400i_abi.h"

static void write_text(const char *text)
{
    uint64_t length = 0;
    while (text[length] != '\0') ++length;
    (void)open400i_write(text, length);
}

static void write_digit(unsigned value)
{
    char digit = (char)('0' + value % 10U);
    (void)open400i_write(&digit, 1);
}

int main(void)
{
    static char value[OPEN400I_PARAMETER_MAX_BYTES];
    unsigned count = 0;
    for (;;) {
        long length = open400i_parameter(count, value, sizeof(value));
        if (length < 0) break;
        write_text("parm ");
        write_digit(count + 1U);
        write_text(": [");
        (void)open400i_write(value, (uint64_t)length);
        write_text("]\n");
        ++count;
    }
    if (count != 0 && open400i_parameter(0, value, 0) != -75 &&
        open400i_parameter(0, value, 0) != 0) {
        write_text("short buffer was not refused\n");
        return 9;
    }
    write_digit(count);
    write_text(" parameter(s)\n");
    static char result[OPEN400I_PARAMETER_MAX_BYTES + 1];
    if (open400i_set_result(result, sizeof(result)) != -90) {
        write_text("long result was not refused\n");
        return 9;
    }
    result[0] = (char)('0' + count);
    result[1] = ':';
    long first = count != 0 ? open400i_parameter(0, result + 2, sizeof(result) - 3) : 0;
    if (first < 0) first = 0;
    (void)open400i_set_result(result, (uint64_t)first + 2U);
    return (int)count;
}
