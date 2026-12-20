/*
 * ============================================================================
 * Open400i Operating System
 * ============================================================================
 *
 * File:        kernel.c
 * Description: Main kernel initialization.
 *
 * ============================================================================
 */

#include "open400i.h"
#include "open400i_abi.h"
#include "open400i_qr.h"

/* Write one big-endian packed word to the pSeries virtual terminal. */
static void console_write_word(uint64_t packed_word, uint64_t length)
{
    register uint64_t r3 __asm__("r3") = 0x58; /* H_PUT_TERM_CHAR */
    register uint64_t r4 __asm__("r4") = OPEN400I_VTY_REG;
    register uint64_t r5 __asm__("r5") = length;
    register uint64_t r6 __asm__("r6") = packed_word;
    register uint64_t r7 __asm__("r7") = 0;

    __asm__ volatile("sc 1"
                     : "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7)
                     :
                     : "memory", "r0", "r8", "r9", "r10", "r11", "r12",
                       "cr0", "ctr", "xer", "lr");
}

/*
 * While a command-script job runs, everything the console prints is also
 * copied here so the job log holds the same text the user saw. Programs use
 * the separate capture in user.c, which records their SYS_WRITE output.
 */
#define CONSOLE_CAPTURE_BYTES 2048U
static uint8_t console_capture[CONSOLE_CAPTURE_BYTES];
static uint32_t console_capture_length;
static int console_capture_active;
static int console_capture_truncated;
/* Work-with lists catch a list command's output here (see work_parse). */
#define WORK_CAPTURE_BYTES 8192U
static char work_capture[WORK_CAPTURE_BYTES];
static uint32_t work_capture_length;
static int work_capture_on;

/*
 * The printer (2026-12-09): a second pSeries virtual terminal, which QEMU
 * connects to a file on the host. 0 when the bytes were taken; the
 * hypervisor's error (H_PARAMETER, -4) when there is no such terminal.
 */
static int64_t printer_put(uint64_t packed_word, uint64_t length)
{
    register uint64_t r3 __asm__("r3") = 0x58; /* H_PUT_TERM_CHAR */
    register uint64_t r4 __asm__("r4") = OPEN400I_PRINTER_REG;
    register uint64_t r5 __asm__("r5") = length;
    register uint64_t r6 __asm__("r6") = packed_word;
    register uint64_t r7 __asm__("r7") = 0;

    __asm__ volatile("sc 1"
                     : "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7)
                     :
                     : "memory", "r0", "r8", "r9", "r10", "r11", "r12",
                       "cr0", "ctr", "xer", "lr");
    return (int64_t)r3;
}

/* 1 when QEMU has the printer terminal. */
static int printer_present(void)
{
    return printer_put(0, 0) == 0;
}

/* Sends bytes to the printer; 0 when all were taken. */
static int printer_write(const char *bytes, uint32_t length)
{
    while (length != 0) {
        uint64_t packed = 0;
        uint32_t count = length < 8U ? length : 8U;
        for (uint32_t i = 0; i < count; ++i)
            packed |= (uint64_t)(uint8_t)bytes[i] << (56U - 8U * i);
        int64_t result;
        uint32_t tries = 0;
        /* H_BUSY (1) and long-busy answers: try again a few times. */
        while ((result = printer_put(packed, count)) != 0 && result > 0 && ++tries < 1000U) {
        }
        if (result != 0) return -1;
        bytes += count;
        length -= count;
    }
    return 0;
}

/*
 * OUTPUT(*PRINT) (2026-12-08): while a display command runs with it, what
 * the command prints goes here instead of the screen, and becomes a
 * spooled file (see spool_finish).
 */
#define SPOOL_CAPTURE_BYTES 32768U
static char spool_capture[SPOOL_CAPTURE_BYTES];
static uint32_t spool_capture_length;
static int spool_capture_on;
static int spool_capture_truncated;
static int spool_escape; /* 1 after ESC, 2 inside ESC [ ... */
static int spool_program_only; /* CALL: only the program's own output */
int console_from_program;

/* Write an arbitrary byte string by packing up to eight bytes per hcall. */
/* The SQL service slot whose statement is running: its output goes there. */
static int sql_service_output = -1;

/*
 * Separate sessions (2026-12-14): session_current is 0 on the main console
 * and k (1 to NET_SESSION_SLOTS) while separate session k runs; its output
 * and input then go through its TCP connection on port 2424 only. See
 * sessions_run() below.
 */
static uint32_t session_current;
static int session_wait_ok;        /* this wait may give way to another session */
static int session_give_way(void);
static void session_input_gone(void);
static uint32_t console_job_id;    /* the console's job number for locks and SQL */
#define SESSION_JOB_BASE 0xFFFF0000U

static void sql_service_tick(int level);

void console_write_bytes(const char *bytes, uint64_t length)
{
    if (sql_service_output >= 0) {
        net_service_write((uint32_t)sql_service_output, bytes, length);
        return;
    }
    sql_service_tick(0); /* a long command's output keeps the service alive */
    if (spool_capture_on && (!spool_program_only || console_from_program)) {
        for (uint64_t i = 0; i < length; ++i) {
            char c = bytes[i];
            if (spool_escape == 1) {
                spool_escape = c == '[' ? 2 : 0;
                continue;
            }
            if (spool_escape == 2) {
                if (c >= 0x40 && c <= 0x7E) spool_escape = 0;
                continue;
            }
            if (c == 27) {
                spool_escape = 1;
                continue;
            }
            if (c == '\r') continue;
            if (spool_capture_length >= SPOOL_CAPTURE_BYTES) {
                spool_capture_truncated = 1;
                break;
            }
            spool_capture[spool_capture_length++] = c;
        }
        return;
    }
    if (console_capture_active) {
        for (uint64_t i = 0; i < length; ++i) {
            if (console_capture_length >= CONSOLE_CAPTURE_BYTES) {
                console_capture_truncated = 1;
                break;
            }
            console_capture[console_capture_length++] = (uint8_t)bytes[i];
        }
    }
    if (work_capture_on) {
        for (uint64_t i = 0; i < length && work_capture_length < WORK_CAPTURE_BYTES; ++i)
            work_capture[work_capture_length++] = bytes[i];
    }
    if (session_current != 0) {
        net_service_write(NET_SERVICE_SLOTS + session_current - 1U, bytes, length);
        return;
    }
    /* A remote console (kernel/net.c, TCP port 23) sees the same output,
     * and the screen model of 5250 sessions (kernel/tn5250.c) follows it. */
    net_remote_write(bytes, length);
    tn5250_output(bytes, length);
    while (length != 0) {
        uint64_t packed = 0;
        uint64_t count = length < 8 ? length : 8;
        for (uint64_t i = 0; i < count; ++i)
            packed |= (uint64_t)(uint8_t)bytes[i] << (56U - 8U * i);
        console_write_word(packed, count);
        bytes += count;
        length -= count;
    }
}

/* Poll one character from the pSeries virtual terminal. */
static void console_remote_event(int event, const uint8_t ip[4]);

/*
 * Console lock (security review N1, 2026-12-06): the remote console and
 * 5250 sessions share the one console session. When a connection arrives
 * while a profile is signed on, the session is locked until someone (on
 * either side) types that profile's password.
 */
static int console_session_profile = -1; /* signed-on profile index */
static int console_lock_pending;
static int console_locking;
static void console_unlock(void);

/* Sign-on display and menus (see menu_run below). */
static int signon_waiting;   /* the profile prompt is waiting for input */
static int signon_redraw;    /* a 5250 session arrived: show the sign-on display */
static int menu_active;      /* the command loop shows menus */
static void signon_screen(void);
static uint32_t signon_displays; /* sign-on displays shown since the last sign-on */

static void console_remote_events(void)
{
    uint8_t ip[4];
    int events = net_remote_event(ip);
    for (int bit = 2; bit >= 1; --bit) {
        if ((events & bit) != 0) console_remote_event(bit, ip);
    }
}

static void console_remote_event(int event, const uint8_t ip[4])
{
    char text[64];
    static const char connected[] = "\nRemote console connected from ";
    static const char closed[] = "\nRemote console closed by ";
    const char *lead = event == 1 ? connected : closed;
    uint32_t length = 0;
    while (lead[length] != '\0') {
        text[length] = lead[length];
        ++length;
    }
    for (uint32_t i = 0; i < 4U; ++i) {
        if (i != 0) text[length++] = '.';
        uint32_t value = ip[i];
        if (value >= 100U) text[length++] = (char)('0' + value / 100U);
        if (value >= 10U) text[length++] = (char)('0' + value / 10U % 10U);
        text[length++] = (char)('0' + value % 10U);
    }
    static const char shared[] = " (it shares this console).\n";
    static const char ended[] = ".\n";
    const char *tail = event == 1 ? shared : ended;
    for (uint32_t i = 0; tail[i] != '\0'; ++i) text[length++] = tail[i];
    console_write_bytes(text, length);
    if (event == 1 && console_session_profile >= 0) console_lock_pending = 1;
    if (event == 1 && console_session_profile < 0 && signon_waiting) signon_redraw = 1;
}

/* The SQL service (below) runs statements only while the console waits at
 * the command line or the profile prompt, when no command is half done;
 * meanwhile it greets, signs on and queues (2026-12-11, sql_service_tick). */
static int sql_service_idle;
static void sql_service_poll(int level);

/* Devices whose interrupts end the idle wait (0: none, only the tick). */
static int device_interrupts;

/* Nothing typed: sleep until a device interrupt or the next tick, at most
 * 10 ms (see user.c). QEMU's console raises no interrupt for a key, so
 * keys are still found by the tick; LAN frames end the sleep at once. */
static void console_idle(void)
{
    open400i_idle_wait(open400i_timebase_hz / 100U);
}

static int console_read_char(uint8_t *character)
{
    if (session_current != 0) {
        /* A separate session reads its own connection only. */
        net_poll();
        sql_service_poll(sql_service_idle ? 2 : 1);
        uint32_t slot = NET_SERVICE_SLOTS + session_current - 1U;
        if (!net_service_connected(slot)) session_input_gone();
        if (net_service_read(slot, character)) return 1;
        if (session_wait_ok) (void)session_give_way();
        return 0;
    }
    net_poll(); /* the network is polled, not interrupt driven */
    sql_service_poll(sql_service_idle ? 2 : 1);
    console_remote_events();
    if (console_lock_pending && !console_locking) console_unlock();
    if (signon_redraw && signon_waiting && net_remote_mode() == 2) {
        signon_redraw = 0;
        *character = 0x12U; /* ends the profile prompt (see console_read_command) */
        return 1;
    }
    /*
     * The firmware hands over up to 16 bytes at once. Until 2026-12-11 only
     * the first was used (the test driver typed slowly enough); since the
     * console sleeps between ticks, several can be waiting, so the rest
     * are kept here for the next calls.
     */
    static uint8_t typed[16];
    static uint32_t typed_next, typed_count;
    if (typed_next < typed_count) {
        *character = typed[typed_next++];
        return 1;
    }
    register uint64_t r3 __asm__("r3") = 0x54; /* H_GET_TERM_CHAR */
    register uint64_t r4 __asm__("r4") = OPEN400I_VTY_REG;
    register uint64_t r5 __asm__("r5") = 0;
    register uint64_t r6 __asm__("r6") = 0;
    register uint64_t r7 __asm__("r7") = 0;
    __asm__ volatile("sc 1"
                     : "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7)
                     :
                     : "memory", "r0", "r8", "r9", "r10", "r11", "r12",
                       "cr0", "ctr", "xer", "lr");
    if ((long)r3 != 0 || r4 == 0) {
        if (net_remote_read(character)) return 1;
        if (session_wait_ok) (void)session_give_way(); /* runs waiting sessions */
        return 0;
    }
    uint64_t count = r4 < 16U ? r4 : 16U;
    for (uint32_t i = 0; i < count; ++i)
        typed[i] = (uint8_t)((i < 8U ? r5 : r6) >> (56U - 8U * (i % 8U)));
    typed_count = (uint32_t)count;
    typed_next = 1;
    *character = typed[0];
    return 1;
}

static uint32_t console_read_line(char *output, uint32_t capacity)
{
    if (capacity < 2U) return 0;
    tn5250_hint_masked(1); /* a 5250 session gets a non-display field */
    uint32_t length = 0;
    for (;;) {
        uint8_t character = 0;
        if (!console_read_char(&character)) {
            console_idle();
            continue;
        }
        if (character == '\r' || character == '\n') {
            if (length == 0) continue;
            output[length] = '\0';
            console_write_bytes("\n", 1);
            return length;
        }
        if (character == 8U || character == 127U) {
            if (length != 0) {
                --length;
                console_write_bytes("\b \b", 3);
            }
            continue;
        }
        if (character < 32U || character > 126U || length + 1U >= capacity)
            continue;
        output[length++] = (char)character;
        console_write_bytes("*", 1);
    }
}

/* Command input is visible; password input above remains masked. */
static uint32_t console_read_command(char *output, uint32_t capacity)
{
    if (capacity < 2U) return 0;
    tn5250_hint_masked(0);
    uint32_t length = 0;
    for (;;) {
        uint8_t character = 0;
        if (!console_read_char(&character)) {
            console_idle();
            continue;
        }
        if (character == 0x12U && signon_waiting) {
            output[0] = (char)0x12;
            output[1] = '\0';
            return 1;
        }
        if (character == '\r' || character == '\n') {
            if (length == 0) continue;
            output[length] = '\0';
            console_write_bytes("\n", 1);
            return length;
        }
        if (character == 8U || character == 127U) {
            if (length != 0) {
                --length;
                console_write_bytes("\b \b", 3);
            }
            continue;
        }
        if (character < 32U || character > 126U || length + 1U >= capacity)
            continue;
        output[length++] = (char)character;
        console_write_bytes((const char *)&output[length - 1U], 1);
    }
}

static int inquiry_take_reply(int slot, char *output, uint32_t capacity,
                              uint32_t *length);

/* Like console_read_command, but an empty line is a valid answer. With
 * inquiry >= 0 (2026-12-14) a reply that another session gave with
 * RPYINQ ends the wait too. */
static uint32_t console_read_reply_for(char *output, uint32_t capacity, int inquiry)
{
    if (capacity < 2U) return 0;
    tn5250_hint_masked(0);
    uint32_t length = 0;
    for (;;) {
        uint8_t character = 0;
        if (!console_read_char(&character)) {
            if (inquiry >= 0) {
                uint32_t typed = length;
                if (inquiry_take_reply(inquiry, output, capacity, &length)) {
                    if (typed != 0) console_write_bytes("\n", 1);
                    return length;
                }
            }
            console_idle();
            continue;
        }
        if (character == '\r' || character == '\n') {
            output[length] = '\0';
            console_write_bytes("\n", 1);
            return length;
        }
        if (character == 8U || character == 127U) {
            if (length != 0) {
                --length;
                console_write_bytes("\b \b", 3);
            }
            continue;
        }
        if (character < 32U || character > 126U || length + 1U >= capacity)
            continue;
        output[length++] = (char)character;
        console_write_bytes((const char *)&output[length - 1U], 1);
    }
}


static uint32_t console_read_reply(char *output, uint32_t capacity)
{
    return console_read_reply_for(output, capacity, -1);
}

static uint64_t console_timebase(void)
{
    uint64_t value;
    __asm__ volatile("mftb %0" : "=r"(value));
    return value;
}

static void console_clear_bytes(char *buffer, uint32_t length)
{
    for (uint32_t i = 0; i < length; ++i) buffer[i] = 0;
}

static void console_write_hex32(uint32_t value);
static void console_write_u32(uint32_t value);
static void console_write_text(const char *text);

/*
 * Security review A1 (2026-12-06): administrators are never disabled by bad
 * passwords, so each failure in a row waits 1, 2, 4, 8, 16, then 30 seconds
 * before the next try. The network keeps being polled meanwhile.
 */
static void signon_failure_delay(uint32_t index)
{
    const struct open400i_user_profile *profile = profile_store_get(index);
    if (profile == 0 || (profile->flags & OPEN400I_PROFILE_SECADM) == 0U) return;
    uint32_t failures = profile->failed_signons;
    if (failures == 0) return;
    uint32_t seconds = failures > 5U ? 30U : 1U << (failures - 1U);
    console_write_text("Next try allowed in ");
    console_write_u32(seconds);
    console_write_text(" s.\n");
    uint64_t end = console_timebase() + (uint64_t)seconds * open400i_timebase_hz;
    while (console_timebase() < end) {
        net_poll();
        sql_service_tick(1);
    }
}

/*
 * Message IDs for command failures (2026-12-06). Each failure message a
 * command prints carries a class, shown as OPN followed by four digits; a
 * script's MONMSG MSGID(...) picks failures by it. The numbers follow the
 * error codes the MI calls return where one fits (2 not found, 13 no
 * authority, ...). Unlike IBM i there is no message file: one ID covers a
 * whole class of failures, and the text stays as each command prints it.
 */
#define OPEN400I_MSG_FAILED   1U  /* command failed (no closer class) */
#define OPEN400I_MSG_NOTFOUND 2U  /* object, library, profile or program */
#define OPEN400I_MSG_CALL     3U  /* a called program or script failed */
#define OPEN400I_MSG_STORAGE  5U  /* storage error */
#define OPEN400I_MSG_AUTH     13U /* not authorized */
#define OPEN400I_MSG_LOCKED   16U /* record locked by another job */
#define OPEN400I_MSG_EXISTS   17U /* already exists */
#define OPEN400I_MSG_INPUT    22U /* command input not valid */
#define OPEN400I_MSG_FULL     28U /* file, queue, table or list full */
#define OPEN400I_MSG_NOTEMPTY 39U /* library not empty */
#define OPEN400I_MSG_NODATA   61U /* no record, entry, key or list member */
#define OPEN400I_MSG_DAMAGED  74U /* damaged, or not that kind of object */
#define OPEN400I_MSG_TOOLONG  90U /* value too long for its target */

/* Class of the last failure message printed; scripts clear it per step. */
static uint32_t failure_message_id;

static void console_failure(uint32_t id, const char *text)
{
    failure_message_id = id;
    console_write_text(text);
}

static uint32_t message_id_for_result(int result)
{
    switch (result) {
    case -2: return OPEN400I_MSG_NOTFOUND;
    case -5: return OPEN400I_MSG_STORAGE;
    case -13: return OPEN400I_MSG_AUTH;
    case -17: return OPEN400I_MSG_EXISTS;
    case -22: return OPEN400I_MSG_INPUT;
    case -28: return OPEN400I_MSG_FULL;
    case -11: case -61: return OPEN400I_MSG_NODATA;
    case -74: return OPEN400I_MSG_DAMAGED;
    case -7: case -75: case -90: return OPEN400I_MSG_TOOLONG;
    default: return OPEN400I_MSG_FAILED;
    }
}

/* A failure message for a store result code: the class follows the code. */
static void console_failure_result(int result, const char *text)
{
    console_failure(message_id_for_result(result), text);
}

/* Writes OPNnnnn (7 characters, no terminator). */
static void message_id_format(uint32_t id, char out[7])
{
    out[0] = 'O'; out[1] = 'P'; out[2] = 'N';
    out[3] = (char)('0' + (id / 1000U) % 10U);
    out[4] = (char)('0' + (id / 100U) % 10U);
    out[5] = (char)('0' + (id / 10U) % 10U);
    out[6] = (char)('0' + id % 10U);
}

/*
 * Severity of a failure class (2026-12-06), shown by DSPMSGD and returned
 * by RCVMSG SEV(&v): 20 a condition a script often expects (already
 * exists, no such record), 30 a usage, lookup or CALL failure, 40
 * authority, damage or a full table, 50 a storage error. Unlike IBM i the
 * severity is fixed per class and nothing (no job LOG level, no SBMJOB
 * end severity) acts on it yet.
 */
static uint32_t message_severity(uint32_t id)
{
    if (id == OPEN400I_MSG_EXISTS || id == OPEN400I_MSG_NODATA || id == OPEN400I_MSG_LOCKED)
        return 20U;
    if (id == OPEN400I_MSG_AUTH || id == OPEN400I_MSG_FULL || id == OPEN400I_MSG_DAMAGED)
        return 40U;
    if (id == OPEN400I_MSG_STORAGE) return 50U;
    return 30U;
}

/* Security audit events (SYSTEM/AUDIT); the codes are stored on disk. */
#define AUDIT_EVENT_SIGNON 1U          /* actor signed on */
#define AUDIT_EVENT_SIGNON_FAILED 2U   /* subject: wrong password */
#define AUDIT_EVENT_LOCKED 3U          /* subject disabled by failed sign-ons */
#define AUDIT_EVENT_SIGNON_DISABLED 4U /* subject is disabled; sign-on refused */
#define AUDIT_EVENT_PASSWORD 5U        /* actor set or changed their password */
#define AUDIT_EVENT_CRTUSRPRF 6U       /* detail: new user ID */
#define AUDIT_EVENT_RESETPWD 7U
#define AUDIT_EVENT_ENABLE 8U
#define AUDIT_EVENT_DISABLE 9U
#define AUDIT_EVENT_DLTUSRPRF 10U      /* detail: retired user ID */
#define AUDIT_EVENT_CHGTIMLMT 11U      /* detail: new limit in seconds */
#define AUDIT_EVENT_SIGNOFF 12U
#define AUDIT_EVENT_RESET 13U          /* a damaged log was replaced */
#define AUDIT_EVENT_RECOVERY 14U       /* SECADM recovered; detail 1 = re-created */
#define AUDIT_EVENT_CHGPWDRULE 15U     /* detail: days*100 + min length*2 + digit */
#define AUDIT_EVENT_GRTPRVAUT 16U      /* subject got private authority; detail: level */
#define AUDIT_EVENT_RVKPRVAUT 17U      /* subject's private authority removed */
#define AUDIT_EVENT_CRTAUTL 18U        /* an authorization list was created */
#define AUDIT_EVENT_DLTAUTL 19U
#define AUDIT_EVENT_ADDAUTLE 20U       /* subject added or changed; detail: level */
#define AUDIT_EVENT_RMVAUTLE 21U       /* subject removed from a list */
#define AUDIT_EVENT_SECAUTL 22U        /* an object was secured (detail 1) or released (0) */
static void audit_record(uint32_t event, uint32_t actor_id, const char *subject,
                         uint32_t detail);

/*
 * Timebase ticks per second, from the CPU node's timebase-frequency (QEMU
 * pseries reports 512 MHz). Used only to turn tick counts into elapsed
 * milliseconds for job reports; 512,000,000 if the FDT does not say.
 */
uint64_t open400i_timebase_hz = 512000000ULL;

/*
 * Wall clock. The firmware's /rtas node names a token for get-time-of-day;
 * QEMU pseries answers RTAS calls made with the KVMPPC_H_RTAS hypercall
 * (0xF000, r4 = argument buffer), with the host's time in UTC. There is no
 * time zone and no way to set the clock from Open400i. Token 0 means the
 * FDT had no such call, and every reader then reports the clock missing.
 */
static uint32_t clock_rtas_token;

struct clock_time {
    uint32_t year, month, day, hour, minute, second;
};

static int clock_read(struct clock_time *now)
{
    /* token, nargs, nret, then 8 returns: status, y, m, d, h, min, s, ns. */
    static uint32_t args[11] __attribute__((aligned(16)));
    if (clock_rtas_token == 0) return 0;
    args[0] = clock_rtas_token;
    args[1] = 0;
    args[2] = 8;
    for (uint32_t i = 3; i < 11U; ++i) args[i] = 0xFFFFFFFFU;
    register uint64_t r3 __asm__("r3") = 0xF000; /* KVMPPC_H_RTAS */
    register uint64_t r4 __asm__("r4") = (uint64_t)(uintptr_t)args;
    __asm__ volatile("sc 1"
                     : "+r"(r3), "+r"(r4)
                     :
                     : "memory", "r0", "r5", "r6", "r7", "r8", "r9", "r10",
                       "r11", "r12", "cr0", "ctr", "xer", "lr");
    if (r3 != 0 || args[3] != 0) return 0;
    if (args[4] < 1970U || args[4] > 9999U || args[5] < 1U || args[5] > 12U ||
        args[6] < 1U || args[6] > 31U || args[7] > 23U || args[8] > 59U ||
        args[9] > 60U) return 0;
    now->year = args[4];
    now->month = args[5];
    now->day = args[6];
    now->hour = args[7];
    now->minute = args[8];
    now->second = args[9];
    return 1;
}

/* Days since 1970-01-01 of a Gregorian date (month 1-12). */
static int64_t clock_days_from_civil(int64_t year, int64_t month, int64_t day)
{
    year -= month <= 2 ? 1 : 0;
    int64_t era = (year >= 0 ? year : year - 399) / 400;
    int64_t year_of_era = year - era * 400;
    int64_t day_of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468;
}

/* The CLOCK system call's wall clock: seconds since 1970-01-01 UTC, or -19. */
/*
 * INPUT system call (2026-12-07): "Input> " and one line, empty allowed.
 * The program's own prompt is ordinary output written before the call.
 */
uint32_t open400i_console_input(char *output, uint32_t capacity)
{
    console_write_text("Input> ");
    return console_read_reply(output, capacity);
}

int64_t open400i_clock_unix_seconds(void)
{
    struct clock_time now;
    if (!clock_read(&now)) return -19;
    return clock_days_from_civil(now.year, now.month, now.day) * 86400 +
           (int64_t)now.hour * 3600 + (int64_t)now.minute * 60 + (int64_t)now.second;
}

static void clock_two_digits(char *out, uint32_t value)
{
    out[0] = (char)('0' + value / 10U % 10U);
    out[1] = (char)('0' + value % 10U);
}

/* "YYYY-MM-DD" into date[10] and "HH:MM:SS" into time[8]. */
static void clock_format(const struct clock_time *now, char date[10], char time[8])
{
    clock_two_digits(date, now->year / 100U);
    clock_two_digits(date + 2, now->year % 100U);
    date[4] = '-';
    clock_two_digits(date + 5, now->month);
    date[7] = '-';
    clock_two_digits(date + 8, now->day);
    clock_two_digits(time, now->hour);
    time[2] = ':';
    clock_two_digits(time + 3, now->minute);
    time[5] = ':';
    clock_two_digits(time + 6, now->second);
}

/* Prints "<label>YYYY-MM-DD HH:MM:SS UTC" or "<label>not available". */
static void clock_write_now(const char *label)
{
    struct clock_time now;
    console_write_text(label);
    if (!clock_read(&now)) {
        console_write_text("not available\n");
        return;
    }
    char date[10], time[8];
    clock_format(&now, date, time);
    console_write_bytes(date, sizeof(date));
    console_write_bytes(" ", 1);
    console_write_bytes(time, sizeof(time));
    console_write_text(" UTC\n");
}

/* Prints "Elapsed: N ms" for the timebase interval since start. */
static void console_write_elapsed(uint64_t start)
{
    uint64_t ticks = console_timebase() - start;
    uint64_t milliseconds = ticks / (open400i_timebase_hz / 1000ULL);
    console_write_text("Elapsed: ");
    console_write_u32(milliseconds > 0xFFFFFFFFULL ? 0xFFFFFFFFU
                                                   : (uint32_t)milliseconds);
    console_write_text(" ms\n");
}

static int parse_job_id(const char *text, uint32_t *job_id);
static int command_equals(const char *left, const char *right);

#define JOB_LOG_HEADER_BYTES 44U
#define JOB_LOG_OUTPUT_BYTES 2048U
#define JOB_LOG_HISTORY_COUNT 4U
/* Job log header flags (see docs/storage-formats.md). */
#define JOB_LOG_FLAG_EXIT_VALID 1U
#define JOB_LOG_FLAG_TRUNCATED 2U
#define JOB_LOG_FLAG_SCRIPT 4U
#define JOB_LOG_FLAG_ENDED 8U /* removed by ENDJOB before it ran */
#define JOB_LOG_FLAG_TIME 16U /* 8-byte finish date/time follows the output */
#define JOB_LOG_TIME_BYTES 8U
static int job_log_save_record(uint32_t user_id, uint32_t job_number,
                               const char *program_name, int run_status,
                               uint32_t exit_status, uint32_t log_flags,
                               const uint8_t *output, uint32_t output_length);
#define JOB_LOG_RECORD_MAX (JOB_LOG_HEADER_BYTES + JOB_LOG_OUTPUT_BYTES + \
                            JOB_LOG_TIME_BYTES)
static uint8_t job_log_record[JOB_LOG_RECORD_MAX];
static uint8_t job_log_scan_record[JOB_LOG_RECORD_MAX];

/*
 * Finish times are stored as two words, YYYYMMDD and HHMMSS (UTC); a date
 * of 0 means the clock was not available.
 */
static void job_time_now(uint32_t *date, uint32_t *time)
{
    struct clock_time now;
    *date = 0;
    *time = 0;
    if (!clock_read(&now)) return;
    *date = now.year * 10000U + now.month * 100U + now.day;
    *time = now.hour * 10000U + now.minute * 100U + now.second;
}

/* Prints " YYYY-MM-DD HH:MM:SS" (with the leading blank) for a stored time. */
static void job_time_write(uint32_t date, uint32_t time)
{
    struct clock_time when = {
        date / 10000U, date / 100U % 100U, date % 100U,
        time / 10000U, time / 100U % 100U, time % 100U
    };
    char date_text[10], time_text[8];
    clock_format(&when, date_text, time_text);
    console_write_bytes(" ", 1);
    console_write_bytes(date_text, sizeof(date_text));
    console_write_bytes(" ", 1);
    console_write_bytes(time_text, sizeof(time_text));
}
static uint8_t object_display_buffer[OPEN400I_OBJECT_MAX_BYTES];

/*
 * Per-profile job queue record, SYSTEM/QUEUE<user-id>.
 *   v1: header 16 bytes (magic, next job ID, count), 20-byte entries.
 *   v2: header adds the job-log ring cursor (20 bytes), same entries.
 *   v3: entries grow to 24 bytes with a flags word (JOB_FLAG_HELD).
 * Older versions load with no flags and are rewritten as v3 on the next save,
 * so a disk used by this kernel cannot go back to an older one.
 */
#define JOB_QUEUE_MAX 4U
#define JOB_QUEUE_HEADER_V1_BYTES 16U
#define JOB_QUEUE_HEADER_BYTES 20U
#define JOB_QUEUE_ENTRY_V2_BYTES 20U
#define JOB_QUEUE_ENTRY_BYTES 24U
#define JOB_FLAG_HELD 0x1U
#define JOB_FLAG_SCRIPT 0x2U /* name is a script object, not a catalog ELF */
/* Bits 16-27: the job's own time limit in seconds (SBMJOB TIMLMT), 0 = none. */
#define JOB_FLAG_LIMIT_SHIFT 16U
#define JOB_FLAG_LIMIT_MASK (0xFFFU << JOB_FLAG_LIMIT_SHIFT)
struct queued_job_entry {
    uint32_t id;
    char program_name[OPEN400I_PROGRAM_NAME_BYTES];
    uint32_t flags;
};
static struct queued_job_entry queued_jobs[JOB_QUEUE_MAX];
static uint32_t queued_job_count;
static uint32_t queued_job_next_id;
static uint32_t queued_job_next_log_slot;
static uint8_t job_queue_record[JOB_QUEUE_HEADER_BYTES +
    JOB_QUEUE_MAX * JOB_QUEUE_ENTRY_BYTES + 4U];
static uint32_t selected_queued_job_id;
static int selected_job_is_queued;

static void job_log_put_be32(uint8_t *buffer, uint32_t offset, uint32_t value)
{
    buffer[offset] = (uint8_t)(value >> 24);
    buffer[offset + 1U] = (uint8_t)(value >> 16);
    buffer[offset + 2U] = (uint8_t)(value >> 8);
    buffer[offset + 3U] = (uint8_t)value;
}

static uint32_t job_log_get_be32(const uint8_t *buffer, uint32_t offset)
{
    return ((uint32_t)buffer[offset] << 24) |
           ((uint32_t)buffer[offset + 1U] << 16) |
           ((uint32_t)buffer[offset + 2U] << 8) | buffer[offset + 3U];
}

static uint32_t job_queue_name(uint32_t user_id, char *name)
{
    static const char prefix[] = "SYSTEM/QUEUE";
    uint32_t length = sizeof(prefix) - 1U;
    for (uint32_t i = 0; i < length; ++i) name[i] = prefix[i];
    char digits[10];
    uint32_t digit_count = 0;
    do {
        digits[digit_count++] = (char)('0' + user_id % 10U);
        user_id /= 10U;
    } while (user_id != 0 && digit_count < sizeof(digits));
    while (digit_count != 0) name[length++] = digits[--digit_count];
    name[length] = '\0';
    return length;
}

static uint32_t job_queue_checksum(const uint8_t *data, uint32_t length)
{
    uint32_t hash = 2166136261U;
    for (uint32_t i = 0; i < length; ++i) {
        hash ^= data[i];
        hash *= 16777619U;
    }
    return hash;
}

static int job_queue_load(uint32_t user_id)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t name_length = job_queue_name(user_id, name);
    /* Kernel read: SYSTEM/ is closed to user IDs; the name encodes the profile. */
    int result = object_store_get_as(0U, name, name_length,
                                     job_queue_record,
                                     sizeof(job_queue_record));
    if (result == -2) {
        queued_job_count = 0;
        queued_job_next_id = 1;
        queued_job_next_log_slot = 0;
        return 0;
    }
    if (result < (int)(JOB_QUEUE_HEADER_V1_BYTES + 4U)) return -1;
    static const char magic_v1[8] = {'O','4','Q','U','E','0','0','1'};
    static const char magic_v2[8] = {'O','4','Q','U','E','0','0','2'};
    static const char magic_v3[8] = {'O','4','Q','U','E','0','0','3'};
    int version = 0;
    uint32_t header_bytes = 0;
    uint32_t entry_bytes = JOB_QUEUE_ENTRY_V2_BYTES;
    int v1 = 1, v2 = 1, v3 = 1;
    for (uint32_t i = 0; i < 8U; ++i) {
        if (job_queue_record[i] != (uint8_t)magic_v1[i]) v1 = 0;
        if (job_queue_record[i] != (uint8_t)magic_v2[i]) v2 = 0;
        if (job_queue_record[i] != (uint8_t)magic_v3[i]) v3 = 0;
    }
    if (v1) { version = 1; header_bytes = JOB_QUEUE_HEADER_V1_BYTES; }
    else if (v2) { version = 2; header_bytes = JOB_QUEUE_HEADER_BYTES; }
    else if (v3) {
        version = 3;
        header_bytes = JOB_QUEUE_HEADER_BYTES;
        entry_bytes = JOB_QUEUE_ENTRY_BYTES;
    }
    else return -1;
    uint32_t count = job_log_get_be32(job_queue_record, 12);
    uint32_t next_id = job_log_get_be32(job_queue_record, 8);
    uint32_t next_log_slot = version >= 2
        ? job_log_get_be32(job_queue_record, 16) : 0;
    uint32_t expected_length = header_bytes + count * entry_bytes + 4U;
    if (count > JOB_QUEUE_MAX || next_id == 0 || result != (int)expected_length ||
        next_log_slot >= JOB_LOG_HISTORY_COUNT ||
        job_log_get_be32(job_queue_record, expected_length - 4U) !=
            job_queue_checksum(job_queue_record, expected_length - 4U))
        return -1;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = header_bytes + i * entry_bytes;
        queued_jobs[i].id = job_log_get_be32(job_queue_record, offset);
        if (queued_jobs[i].id == 0) return -1;
        queued_jobs[i].flags = version == 3
            ? job_log_get_be32(job_queue_record, offset + 20U) : 0U;
        if ((queued_jobs[i].flags &
             ~(JOB_FLAG_HELD | JOB_FLAG_SCRIPT | JOB_FLAG_LIMIT_MASK)) != 0U ||
            (queued_jobs[i].flags >> JOB_FLAG_LIMIT_SHIFT) > OPEN400I_TIME_LIMIT_MAX)
            return -1;
        uint32_t name_length = 0;
        while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
               job_queue_record[offset + 4U + name_length] != 0) {
            queued_jobs[i].program_name[name_length] =
                (char)job_queue_record[offset + 4U + name_length];
            ++name_length;
        }
        if (name_length == 0 || name_length >= OPEN400I_PROGRAM_NAME_BYTES)
            return -1;
        queued_jobs[i].program_name[name_length] = '\0';
    }
    queued_job_count = count;
    queued_job_next_id = next_id;
    queued_job_next_log_slot = next_log_slot;
    return 0;
}

static int job_queue_save(uint32_t user_id)
{
    uint32_t length = JOB_QUEUE_HEADER_BYTES +
        queued_job_count * JOB_QUEUE_ENTRY_BYTES + 4U;
    for (uint32_t i = 0; i < length; ++i) job_queue_record[i] = 0;
    static const char magic[8] = {'O','4','Q','U','E','0','0','3'};
    for (uint32_t i = 0; i < sizeof(magic); ++i)
        job_queue_record[i] = (uint8_t)magic[i];
    job_log_put_be32(job_queue_record, 8, queued_job_next_id);
    job_log_put_be32(job_queue_record, 12, queued_job_count);
    job_log_put_be32(job_queue_record, 16, queued_job_next_log_slot);
    for (uint32_t i = 0; i < queued_job_count; ++i) {
        uint32_t offset = JOB_QUEUE_HEADER_BYTES + i * JOB_QUEUE_ENTRY_BYTES;
        job_log_put_be32(job_queue_record, offset, queued_jobs[i].id);
        for (uint32_t n = 0; n < OPEN400I_PROGRAM_NAME_BYTES; ++n)
            job_queue_record[offset + 4U + n] =
                (uint8_t)queued_jobs[i].program_name[n];
        job_log_put_be32(job_queue_record, offset + 20U, queued_jobs[i].flags);
    }
    job_log_put_be32(job_queue_record, length - 4U,
                     job_queue_checksum(job_queue_record, length - 4U));
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t name_length = job_queue_name(user_id, name);
    return object_store_put_owned(user_id, name, name_length, job_queue_record,
                               length);
}

static int job_queue_enqueue(uint32_t user_id, const char *program_name,
                             uint32_t flags, uint32_t *job_id)
{
    if (job_queue_load(user_id) != 0) return -5;
    if (queued_job_count >= JOB_QUEUE_MAX || queued_job_next_id == UINT32_MAX)
        return -28;
    struct queued_job_entry *entry = &queued_jobs[queued_job_count];
    entry->id = queued_job_next_id++;
    for (uint32_t i = 0; i < OPEN400I_PROGRAM_NAME_BYTES; ++i)
        entry->program_name[i] = program_name[i];
    entry->flags = flags;
    ++queued_job_count;
    int result = job_queue_save(user_id);
    if (result != 0) {
        --queued_job_count;
        --queued_job_next_id;
        return result;
    }
    *job_id = entry->id;
    return 0;
}

static int job_queue_allocate_id(uint32_t user_id, uint32_t *job_id)
{
    if (job_queue_load(user_id) != 0 || queued_job_next_id == UINT32_MAX)
        return -5;
    uint32_t allocated = queued_job_next_id++;
    if (job_queue_save(user_id) != 0) {
        --queued_job_next_id;
        return -5;
    }
    *job_id = allocated;
    return 0;
}

static int job_queue_allocate_log_slot(uint32_t user_id, uint32_t *slot)
{
    if (job_queue_load(user_id) != 0) return -5;
    uint32_t allocated = queued_job_next_log_slot;
    queued_job_next_log_slot =
        (queued_job_next_log_slot + 1U) % JOB_LOG_HISTORY_COUNT;
    if (job_queue_save(user_id) != 0) {
        queued_job_next_log_slot = allocated;
        return -5;
    }
    *slot = allocated;
    return 0;
}

static int job_queue_find(uint32_t job_id)
{
    for (uint32_t i = 0; i < queued_job_count; ++i)
        if (queued_jobs[i].id == job_id) return (int)i;
    return -1;
}

/* Removes a pending job by ID; returns 0, -2 if absent, or a storage error. */
static int job_queue_remove(uint32_t user_id, uint32_t job_id)
{
    if (job_queue_load(user_id) != 0) return -5;
    int index = job_queue_find(job_id);
    if (index < 0) return -2;
    for (uint32_t i = (uint32_t)index + 1U; i < queued_job_count; ++i)
        queued_jobs[i - 1U] = queued_jobs[i];
    --queued_job_count;
    return job_queue_save(user_id);
}

static void job_queue_remove_completed(uint32_t user_id, uint32_t job_id)
{
    int result = job_queue_remove(user_id, job_id);
    if (result != 0 && result != -2)
        console_write_text("Job queue update failed; job may be retried.\n");
}

static int script_job_run(uint32_t user_id, uint32_t job_id,
                          const char *script_name,
                          const struct open400i_program_entry *programs,
                          uint32_t program_count);

static int job_queue_select(uint32_t user_id,
                            const struct open400i_program_entry *programs,
                            uint32_t program_count)
{
    if (job_queue_load(user_id) != 0) {
        console_write_bytes("Job queue data is invalid.\n", 27);
        return -1;
    }
    if (queued_job_count == 0) {
        console_write_bytes("No pending jobs.\n", 17);
        return -1;
    }
    /* RUNJOB takes the oldest job that is not held; held jobs keep their place. */
    uint32_t ready = 0;
    while (ready < queued_job_count &&
           (queued_jobs[ready].flags & JOB_FLAG_HELD) != 0U) ++ready;
    if (ready == queued_job_count) {
        console_write_text("No ready jobs; all pending jobs are held. Use RLSJOB.\n");
        return -1;
    }
    /* The job's TIMLMT, if any, applies to every program it runs. */
    open400i_job_time_limit_seconds =
        (queued_jobs[ready].flags & JOB_FLAG_LIMIT_MASK) >> JOB_FLAG_LIMIT_SHIFT;
    if ((queued_jobs[ready].flags & JOB_FLAG_SCRIPT) != 0U) {
        /* 0 tells the caller to halt: a program step failed to clean up. */
        int script_result = script_job_run(user_id, queued_jobs[ready].id,
                                           queued_jobs[ready].program_name,
                                           programs, program_count);
        open400i_job_time_limit_seconds = 0;
        return script_result < 0 ? 0 : -1;
    }
    for (uint32_t p = 0; p < program_count; ++p) {
        if (!command_equals(queued_jobs[ready].program_name, programs[p].name))
            continue;
        selected_queued_job_id = queued_jobs[ready].id;
        selected_job_is_queued = 1;
        console_write_bytes("Running queued job ", 19);
        console_write_u32(selected_queued_job_id);
        console_write_bytes("\n", 1);
        return (int)p + 1;
    }
    console_failure(OPEN400I_MSG_NOTFOUND, "Queued program is not in this catalog.\n");
    return -1;
}

static void job_queue_display(uint32_t user_id)
{
    if (job_queue_load(user_id) != 0) {
        console_write_bytes("Job queue data is invalid.\n", 27);
        return;
    }
    console_write_bytes("Pending jobs:\n", 14);
    for (uint32_t i = 0; i < queued_job_count; ++i) {
        console_write_bytes("  ", 2);
        console_write_u32(queued_jobs[i].id);
        console_write_bytes(" ", 1);
        uint32_t length = 0;
        while (length < OPEN400I_PROGRAM_NAME_BYTES &&
               queued_jobs[i].program_name[length] != '\0') ++length;
        console_write_bytes(queued_jobs[i].program_name, length);
        if ((queued_jobs[i].flags & JOB_FLAG_SCRIPT) != 0U)
            console_write_text(" (script)");
        uint32_t limit = (queued_jobs[i].flags & JOB_FLAG_LIMIT_MASK) >>
                         JOB_FLAG_LIMIT_SHIFT;
        if (limit != 0) {
            console_write_text(" TIMLMT(");
            console_write_u32(limit);
            console_write_text(")");
        }
        console_write_text((queued_jobs[i].flags & JOB_FLAG_HELD) != 0U
                           ? " HELD\n" : " READY\n");
    }
    if (queued_job_count == 0) console_write_text("  (none)\n");
}

/*
 * HLDJOB/RLSJOB/ENDJOB act only on the signed-on profile's pending jobs: a
 * job that already ran is in WRKJOBH instead, and jobs never run concurrently,
 * so there is no active job to hold or end.
 */
static void command_job_control(uint32_t user_id, const char *arguments,
                                int action)
{
    uint32_t job_id = 0;
    if (!parse_job_id(arguments, &job_id)) {
        /*
         * No static table of string pointers here: the kernel runs at a
         * relocated address and initialized pointer data is not adjusted.
         */
        console_write_text(action == 0 ? "Usage: HLDJOB job-id\n"
                           : action == 1 ? "Usage: RLSJOB job-id\n"
                           : "Usage: ENDJOB job-id\n");
        return;
    }
    if (job_queue_load(user_id) != 0) {
        console_write_bytes("Job queue data is invalid.\n", 27);
        return;
    }
    int index = job_queue_find(job_id);
    if (index < 0) {
        console_failure(OPEN400I_MSG_NODATA, "No pending job with that ID.\n");
        return;
    }
    int result;
    if (action == 2) {
        /*
         * Record the end in the job history first, so DSPJOB and WRKJOBH can
         * still answer for this job ID. If the system stops between the two
         * writes, the job is still queued and ENDJOB can simply be repeated.
         */
        char name[OPEN400I_PROGRAM_NAME_BYTES];
        for (uint32_t n = 0; n < OPEN400I_PROGRAM_NAME_BYTES; ++n)
            name[n] = queued_jobs[index].program_name[n];
        name[OPEN400I_PROGRAM_NAME_BYTES - 1U] = '\0';
        uint32_t flags = JOB_LOG_FLAG_ENDED |
            ((queued_jobs[index].flags & JOB_FLAG_SCRIPT) ? JOB_LOG_FLAG_SCRIPT : 0U);
        static const char note[] = "Ended by ENDJOB before it ran.\n";
        result = job_log_save_record(user_id, job_id, name, 0, 0, flags,
                                     (const uint8_t *)note, sizeof(note) - 1U);
        if (result == 0) result = job_queue_remove(user_id, job_id);
    } else {
        uint32_t held = action == 0 ? JOB_FLAG_HELD : 0U;
        if ((queued_jobs[index].flags & JOB_FLAG_HELD) == held) {
            console_write_text(held ? "Job is already held.\n" : "Job is not held.\n");
            return;
        }
        queued_jobs[index].flags = (queued_jobs[index].flags & ~JOB_FLAG_HELD) | held;
        result = job_queue_save(user_id);
    }
    if (result != 0) {
        console_write_text("Could not save job queue.\n");
        return;
    }
    console_write_text("Job ");
    console_write_u32(job_id);
    console_write_text(action == 0 ? " held.\n" : action == 1 ? " released.\n"
                       : " ended before it ran; removed from the queue.\n");
}

/* DSPJOB <id> for a job that has not run yet reports its queue status. */
static int job_queue_report_pending(uint32_t user_id, uint32_t job_id)
{
    if (job_id == 0 || job_queue_load(user_id) != 0) return 0;
    int index = job_queue_find(job_id);
    if (index < 0) return 0;
    console_write_text("Job ");
    console_write_u32(job_id);
    console_write_text((queued_jobs[index].flags & JOB_FLAG_HELD) != 0U
                       ? " is pending and held; it has not run.\n"
                       : " is pending; RUNJOB will run it in queue order.\n");
    return 1;
}

static uint32_t job_log_name(uint32_t user_id, uint32_t slot, char *name)
{
    static const char prefix[] = "SYSTEM/LOG";
    uint32_t length = sizeof(prefix) - 1U;
    for (uint32_t i = 0; i < length; ++i) name[i] = prefix[i];
    char digits[10];
    uint32_t digit_count = 0;
    do {
        digits[digit_count++] = (char)('0' + user_id % 10U);
        user_id /= 10U;
    } while (user_id != 0 && digit_count < sizeof(digits));
    while (digit_count != 0) name[length++] = digits[--digit_count];
    name[length++] = '_';
    name[length++] = (char)('0' + slot);
    name[length] = '\0';
    return length;
}


/*
 * Job status index, SYSTEM/JOBIDX<user-id>, owned by the profile: the final
 * state of the last JOB_INDEX_MAX jobs (completed or ended), so DSPJOB can
 * still answer after the four retained logs have moved on. Record v2:
 * "O4JIDX02", count, then entries of job ID, exit status, job log flags,
 * the 16-byte job name, finish date and finish time (0 = unknown), then an
 * FNV-1a checksum. v1 ("O4JIDX01") entries lack the two time words; they
 * are widened on load. Best effort: the job log is the primary record, so a
 * failed index update is reported and ignored.
 */
#define JOB_INDEX_MAX 32U
#define JOB_INDEX_HEADER_BYTES 12U
#define JOB_INDEX_ENTRY_V1_BYTES (12U + OPEN400I_PROGRAM_NAME_BYTES)
#define JOB_INDEX_ENTRY_BYTES (JOB_INDEX_ENTRY_V1_BYTES + 8U)
static uint8_t job_index_record[JOB_INDEX_HEADER_BYTES +
    JOB_INDEX_MAX * JOB_INDEX_ENTRY_BYTES + 4U];

static uint32_t job_index_name(uint32_t user_id, char *name)
{
    static const char prefix[] = "SYSTEM/JOBIDX";
    uint32_t length = sizeof(prefix) - 1U;
    for (uint32_t i = 0; i < length; ++i) name[i] = prefix[i];
    char digits[10];
    uint32_t digit_count = 0;
    do {
        digits[digit_count++] = (char)('0' + user_id % 10U);
        user_id /= 10U;
    } while (user_id != 0 && digit_count < sizeof(digits));
    while (digit_count != 0) name[length++] = digits[--digit_count];
    name[length] = '\0';
    return length;
}

/*
 * System settings, SYSTEM/SETTINGS (kernel-owned): "O4SET001", the program
 * time limit in seconds (4), the minimum password length (1; 0 = default 4),
 * password flags (1; bit 0 = a digit is required), password expiry in days
 * (2; 0 = never, up to 366), then FNV-1a. Missing means defaults. Before
 * 2026-12-06 bytes 12-15 were all reserved and zero, which reads as the
 * default password rules.
 */
static uint32_t password_rule_min_length = OPEN400I_PASSWORD_MIN_LENGTH;
static uint32_t password_rule_flags;
static uint32_t password_rule_expire_days;
#define SETTINGS_RECORD_BYTES 20U
static const char settings_name[] = "SYSTEM/SETTINGS";

static void settings_load(void)
{
    uint8_t record[SETTINGS_RECORD_BYTES + 4U];
    int result = object_store_get_as(0U, settings_name, sizeof(settings_name) - 1U,
                                     record, sizeof(record));
    if (result == -2) return;
    static const char magic[] = "O4SET001";
    int valid = result == (int)SETTINGS_RECORD_BYTES;
    for (uint32_t i = 0; valid && i < 8U; ++i)
        if (record[i] != (uint8_t)magic[i]) valid = 0;
    uint32_t limit = valid ? job_log_get_be32(record, 8) : 0U;
    uint32_t min_length = valid ? record[12] : 0U;
    uint32_t flags = valid ? record[13] : 0U;
    if (min_length == 0) min_length = OPEN400I_PASSWORD_MIN_LENGTH;
    if (!valid || job_log_get_be32(record, 16) != job_queue_checksum(record, 16) ||
        limit == 0 || limit > OPEN400I_TIME_LIMIT_MAX ||
        min_length < OPEN400I_PASSWORD_MIN_LENGTH ||
        min_length > OPEN400I_PASSWORD_MAX_MINLEN || (flags & ~1U) != 0U ||
        ((uint32_t)record[14] << 8 | record[15]) > OPEN400I_PASSWORD_MAX_EXPDAYS) {
        console_write_text("System settings damaged; defaults used.\n");
        return;
    }
    open400i_user_time_limit_seconds = limit;
    password_rule_min_length = min_length;
    password_rule_flags = flags;
    password_rule_expire_days = (uint32_t)record[14] << 8 | record[15];
    profile_store_set_rules(min_length, (int)(flags & 1U));
}

/* Returns 0 when the current settings were written. */
static int settings_save(void)
{
    uint8_t record[SETTINGS_RECORD_BYTES];
    static const char magic[] = "O4SET001";
    for (uint32_t i = 0; i < 8U; ++i) record[i] = (uint8_t)magic[i];
    job_log_put_be32(record, 8, open400i_user_time_limit_seconds);
    job_log_put_be32(record, 12, 0);
    record[12] = (uint8_t)password_rule_min_length;
    record[13] = (uint8_t)password_rule_flags;
    record[14] = (uint8_t)(password_rule_expire_days >> 8);
    record[15] = (uint8_t)password_rule_expire_days;
    job_log_put_be32(record, 16, job_queue_checksum(record, 16));
    return object_store_put(settings_name, sizeof(settings_name) - 1U,
                            record, sizeof(record));
}

/*
 * Security audit log, SYSTEM/AUDIT (kernel-owned, reachable only by the
 * kernel). Record: "O4AUD001", the sequence number of the next event (4),
 * the entry count (4), then up to AUDIT_MAX entries oldest first, then
 * FNV-1a over everything before it. Entry (40 bytes): sequence, date
 * (YYYYMMDD, 0 = no clock), time (HHMMSS), event code, actor user ID,
 * detail word, actor name[8], subject profile name[8]. When full, the
 * oldest entry is dropped. This is a small ring, not a tamper-proof journal.
 */
#define AUDIT_MAX 64U
#define AUDIT_HEADER_BYTES 16U
#define AUDIT_ENTRY_BYTES 40U
static const char audit_name[] = "SYSTEM/AUDIT";
static uint8_t audit_buffer[AUDIT_HEADER_BYTES + AUDIT_MAX * AUDIT_ENTRY_BYTES + 4U];

/* Loads SYSTEM/AUDIT into audit_buffer; returns the entry count, or -1. */
static int audit_load(void)
{
    int result = object_store_get_as(0U, audit_name, sizeof(audit_name) - 1U,
                                     audit_buffer, sizeof(audit_buffer));
    static const char magic[] = "O4AUD001";
    if (result == -2) {
        for (uint32_t i = 0; i < AUDIT_HEADER_BYTES; ++i) audit_buffer[i] = 0;
        for (uint32_t i = 0; i < 8U; ++i) audit_buffer[i] = (uint8_t)magic[i];
        job_log_put_be32(audit_buffer, 8, 1U);
        return 0;
    }
    if (result < (int)(AUDIT_HEADER_BYTES + 4U)) return -1;
    for (uint32_t i = 0; i < 8U; ++i)
        if (audit_buffer[i] != (uint8_t)magic[i]) return -1;
    uint32_t count = job_log_get_be32(audit_buffer, 12);
    if (count > AUDIT_MAX) return -1;
    uint32_t body = AUDIT_HEADER_BYTES + count * AUDIT_ENTRY_BYTES;
    if (result != (int)(body + 4U) ||
        job_log_get_be32(audit_buffer, body) != job_queue_checksum(audit_buffer, body))
        return -1;
    return (int)count;
}

static void audit_copy_name(uint8_t *target, const char *name)
{
    uint32_t i = 0;
    for (; name != 0 && i < 8U && name[i] != '\0'; ++i) target[i] = (uint8_t)name[i];
    for (; i < 8U; ++i) target[i] = 0;
}

/*
 * Appends one event. The actor's name is copied in, so the entry still
 * reads correctly after the profile is deleted. A damaged log is replaced
 * by a new one that starts with an AUDIT_EVENT_RESET entry. Failures are
 * reported but never stop the action being audited.
 */
static void audit_record(uint32_t event, uint32_t actor_id, const char *subject,
                         uint32_t detail)
{
    int count = audit_load();
    if (count < 0) {
        /* Reached once from the outer call; the nested RESET call stays quiet. */
        if (event != AUDIT_EVENT_RESET)
            console_write_text("Audit log damaged; starting a new one.\n");
        static const char magic[] = "O4AUD001";
        for (uint32_t i = 0; i < AUDIT_HEADER_BYTES; ++i) audit_buffer[i] = 0;
        for (uint32_t i = 0; i < 8U; ++i) audit_buffer[i] = (uint8_t)magic[i];
        job_log_put_be32(audit_buffer, 8, 1U);
        count = 0;
        if (event != AUDIT_EVENT_RESET) {
            audit_record(AUDIT_EVENT_RESET, 0U, 0, 0U);
            count = audit_load();
            if (count < 0) return;
        }
    }
    uint32_t entries = (uint32_t)count;
    if (entries == AUDIT_MAX) {
        for (uint32_t i = AUDIT_HEADER_BYTES;
             i + AUDIT_ENTRY_BYTES < AUDIT_HEADER_BYTES + AUDIT_MAX * AUDIT_ENTRY_BYTES; ++i)
            audit_buffer[i] = audit_buffer[i + AUDIT_ENTRY_BYTES];
        --entries;
    }
    uint32_t sequence = job_log_get_be32(audit_buffer, 8);
    uint8_t *entry = audit_buffer + AUDIT_HEADER_BYTES + entries * AUDIT_ENTRY_BYTES;
    uint32_t date = 0, time = 0;
    job_time_now(&date, &time);
    job_log_put_be32(entry, 0, sequence);
    job_log_put_be32(entry, 4, date);
    job_log_put_be32(entry, 8, time);
    job_log_put_be32(entry, 12, event);
    job_log_put_be32(entry, 16, actor_id);
    job_log_put_be32(entry, 20, detail);
    int actor = actor_id != 0 ? profile_store_find_user(actor_id) : -1;
    audit_copy_name(entry + 24, actor >= 0 ? profile_store_get((uint32_t)actor)->name : 0);
    audit_copy_name(entry + 32, subject);
    ++entries;
    job_log_put_be32(audit_buffer, 8, sequence + 1U);
    job_log_put_be32(audit_buffer, 12, entries);
    uint32_t body = AUDIT_HEADER_BYTES + entries * AUDIT_ENTRY_BYTES;
    job_log_put_be32(audit_buffer, body, job_queue_checksum(audit_buffer, body));
    if (object_store_put(audit_name, sizeof(audit_name) - 1U, audit_buffer, body + 4U) != 0)
        console_write_text("Could not write audit record.\n");
}

/* Loads the index into job_index_record; returns the entry count or -1. */
static int job_index_load(uint32_t user_id)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t name_length = job_index_name(user_id, name);
    int result = object_store_get_as(0U, name, name_length, job_index_record,
                                     sizeof(job_index_record));
    if (result == -2) return 0;
    static const char magic[] = "O4JIDX0";
    if (result < (int)(JOB_INDEX_HEADER_BYTES + 4U)) return -1;
    for (uint32_t i = 0; i < 7U; ++i)
        if (job_index_record[i] != (uint8_t)magic[i]) return -1;
    uint32_t entry_bytes;
    if (job_index_record[7] == '2') entry_bytes = JOB_INDEX_ENTRY_BYTES;
    else if (job_index_record[7] == '1') entry_bytes = JOB_INDEX_ENTRY_V1_BYTES;
    else return -1;
    uint32_t count = job_log_get_be32(job_index_record, 8);
    if (count > JOB_INDEX_MAX) return -1;
    uint32_t body = JOB_INDEX_HEADER_BYTES + count * entry_bytes;
    if (result != (int)(body + 4U) ||
        job_log_get_be32(job_index_record, body) !=
            job_queue_checksum(job_index_record, body)) return -1;
    if (entry_bytes != JOB_INDEX_ENTRY_BYTES) {
        /* v1: widen each entry in place, last first, with an unknown time. */
        for (uint32_t i = count; i != 0; --i) {
            uint32_t from = JOB_INDEX_HEADER_BYTES + (i - 1U) * entry_bytes;
            uint32_t to = JOB_INDEX_HEADER_BYTES + (i - 1U) * JOB_INDEX_ENTRY_BYTES;
            for (uint32_t n = entry_bytes; n != 0; --n)
                job_index_record[to + n - 1U] = job_index_record[from + n - 1U];
            for (uint32_t n = entry_bytes; n < JOB_INDEX_ENTRY_BYTES; ++n)
                job_index_record[to + n] = 0;
        }
        job_index_record[7] = '2'; /* the checksum is redone on the next save */
    }
    return (int)count;
}

/* Appends a final state, dropping the oldest entry when full. */
static void job_index_add(uint32_t user_id, uint32_t job_id, const char *job_name,
                          uint32_t exit_status, uint32_t flags,
                          uint32_t finish_date, uint32_t finish_time)
{
    int count = job_index_load(user_id);
    if (count < 0) count = 0; /* start over rather than keep a damaged index */
    if ((uint32_t)count == JOB_INDEX_MAX) {
        for (uint32_t i = JOB_INDEX_HEADER_BYTES + JOB_INDEX_ENTRY_BYTES;
             i < JOB_INDEX_HEADER_BYTES + JOB_INDEX_MAX * JOB_INDEX_ENTRY_BYTES; ++i)
            job_index_record[i - JOB_INDEX_ENTRY_BYTES] = job_index_record[i];
        --count;
    }
    static const char magic[] = "O4JIDX02";
    for (uint32_t i = 0; i < 8U; ++i) job_index_record[i] = (uint8_t)magic[i];
    uint32_t offset = JOB_INDEX_HEADER_BYTES + (uint32_t)count * JOB_INDEX_ENTRY_BYTES;
    job_log_put_be32(job_index_record, offset, job_id);
    job_log_put_be32(job_index_record, offset + 4U, exit_status);
    job_log_put_be32(job_index_record, offset + 8U, flags);
    uint32_t n = 0;
    for (; n < OPEN400I_PROGRAM_NAME_BYTES - 1U && job_name[n] != '\0'; ++n)
        job_index_record[offset + 12U + n] = (uint8_t)job_name[n];
    for (; n < OPEN400I_PROGRAM_NAME_BYTES; ++n)
        job_index_record[offset + 12U + n] = 0;
    job_log_put_be32(job_index_record, offset + JOB_INDEX_ENTRY_V1_BYTES, finish_date);
    job_log_put_be32(job_index_record, offset + JOB_INDEX_ENTRY_V1_BYTES + 4U,
                     finish_time);
    ++count;
    job_log_put_be32(job_index_record, 8, (uint32_t)count);
    uint32_t body = JOB_INDEX_HEADER_BYTES + (uint32_t)count * JOB_INDEX_ENTRY_BYTES;
#ifdef OPEN400I_JOBIDX_WRITE_V1
    /*
     * Test-only build (make check-jobidx-upgrade): write the older v1 layout
     * so the current kernel's upgrade path can be checked against it.
     */
    job_index_record[7] = '1';
    for (uint32_t i = 0; i < (uint32_t)count; ++i)
        for (uint32_t b = 0; b < JOB_INDEX_ENTRY_V1_BYTES; ++b)
            job_index_record[JOB_INDEX_HEADER_BYTES + i * JOB_INDEX_ENTRY_V1_BYTES + b] =
                job_index_record[JOB_INDEX_HEADER_BYTES + i * JOB_INDEX_ENTRY_BYTES + b];
    body = JOB_INDEX_HEADER_BYTES + (uint32_t)count * JOB_INDEX_ENTRY_V1_BYTES;
#endif
    job_log_put_be32(job_index_record, body,
                     job_queue_checksum(job_index_record, body));
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t name_length = job_index_name(user_id, name);
    if (object_store_put_owned(user_id, name, name_length, job_index_record,
                               body + 4U) != 0)
        console_write_text("Job status index not updated.\n");
}

/* "\nFinished: ... UTC" (or "Ended:") for an index entry with a known time. */
static void job_index_write_time(uint32_t offset, uint32_t flags)
{
    uint32_t date = job_log_get_be32(job_index_record, offset + JOB_INDEX_ENTRY_V1_BYTES);
    if (date == 0) return;
    console_write_text((flags & JOB_LOG_FLAG_ENDED) ? "\nEnded:" : "\nFinished:");
    job_time_write(date, job_log_get_be32(job_index_record,
                                          offset + JOB_INDEX_ENTRY_V1_BYTES + 4U));
    console_write_text(" UTC");
}

/*
 * DSPJOB <id> fallback when the log is gone: prints the indexed final state.
 * Returns 1 if the job was found.
 */
static int job_index_report(uint32_t user_id, uint32_t job_id)
{
    int count = job_index_load(user_id);
    for (int i = count - 1; i >= 0; --i) {
        uint32_t offset = JOB_INDEX_HEADER_BYTES + (uint32_t)i * JOB_INDEX_ENTRY_BYTES;
        if (job_log_get_be32(job_index_record, offset) != job_id) continue;
        uint32_t flags = job_log_get_be32(job_index_record, offset + 8U);
        uint32_t name_length = 0;
        while (name_length < OPEN400I_PROGRAM_NAME_BYTES - 1U &&
               job_index_record[offset + 12U + name_length] != 0) ++name_length;
        console_write_text("Job ");
        console_write_u32(job_id);
        console_write_text(" Program: ");
        console_write_bytes((const char *)(job_index_record + offset + 12U), name_length);
        if (flags & JOB_LOG_FLAG_SCRIPT) console_write_text(" (script)");
        if (flags & JOB_LOG_FLAG_ENDED) {
            console_write_text(" Status: ENDED (did not run)");
        } else {
            console_write_text(" Exit status: 0x");
            console_write_hex32(job_log_get_be32(job_index_record, offset + 4U));
        }
        job_index_write_time(offset, flags);
        console_write_text("\nIts log is no longer retained (only the last 4 are kept).\n");
        return 1;
    }
    return 0;
}

/* Writes one completed-job log into the next history slot. */
static int job_log_save_record(uint32_t user_id, uint32_t job_number,
                               const char *program_name, int run_status,
                               uint32_t exit_status, uint32_t log_flags,
                               const uint8_t *output, uint32_t output_length)
{
    if (output_length > JOB_LOG_OUTPUT_BYTES) return -1;
    uint32_t finish_date = 0, finish_time = 0;
    job_time_now(&finish_date, &finish_time);
    if (finish_date != 0) log_flags |= JOB_LOG_FLAG_TIME;
    else log_flags &= ~JOB_LOG_FLAG_TIME;
    uint32_t slot = 0;
    if (job_queue_allocate_log_slot(user_id, &slot) != 0) return -1;
    for (uint32_t i = 0; i < sizeof(job_log_record); ++i)
        job_log_record[i] = 0;
    static const char magic[] = "O4JOB001";
    for (uint32_t i = 0; i < sizeof(magic) - 1U; ++i)
        job_log_record[i] = (uint8_t)magic[i];
    job_log_put_be32(job_log_record, 8, job_number);
    job_log_put_be32(job_log_record, 12, exit_status);
    job_log_put_be32(job_log_record, 16, (uint32_t)run_status);
    job_log_put_be32(job_log_record, 20, log_flags);
    uint32_t name_length = 0;
    while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
           program_name[name_length] != '\0') {
        job_log_record[24U + name_length] = (uint8_t)program_name[name_length];
        ++name_length;
    }
    job_log_put_be32(job_log_record, 40, output_length);
    for (uint32_t i = 0; i < output_length; ++i)
        job_log_record[JOB_LOG_HEADER_BYTES + i] = output[i];
    uint32_t record_length = JOB_LOG_HEADER_BYTES + output_length;
    if (log_flags & JOB_LOG_FLAG_TIME) {
        job_log_put_be32(job_log_record, record_length, finish_date);
        job_log_put_be32(job_log_record, record_length + 4U, finish_time);
        record_length += JOB_LOG_TIME_BYTES;
    }
    char object_name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t object_name_length = job_log_name(user_id, slot,
                                               object_name);
    int result = object_store_put_owned(user_id, object_name, object_name_length,
                                        job_log_record, record_length);
    if (result == 0)
        job_index_add(user_id, job_number, program_name, exit_status, log_flags,
                      finish_date, finish_time);
    return result;
}

/* Saves the log of the user program that just ran. */
static int job_log_save(uint32_t user_id, uint32_t job_number,
                        const char *program_name, int run_status)
{
    const uint8_t *output = 0;
    uint32_t output_length = user_program_output(&output);
    return job_log_save_record(user_id, job_number, program_name, run_status,
        (uint32_t)open400i_user_exit_status,
        (open400i_user_exit_valid ? JOB_LOG_FLAG_EXIT_VALID : 0U) |
        (user_program_output_truncated() ? JOB_LOG_FLAG_TRUNCATED : 0U),
        output, output_length);
}

/*
 * Checks a loaded job log of `result` bytes: magic, a job ID, and a length
 * that matches the output plus the finish time when its flag is set.
 */
static int job_log_record_valid(const uint8_t *record, int result)
{
    if (result < (int)JOB_LOG_HEADER_BYTES ||
        record[0] != 'O' || record[1] != '4' || record[2] != 'J' ||
        record[3] != 'O' || record[4] != 'B' || record[5] != '0' ||
        record[6] != '0' || record[7] != '1' ||
        job_log_get_be32(record, 8) == 0) return 0;
    uint32_t output_length = job_log_get_be32(record, 40);
    uint32_t extra = (record[23] & JOB_LOG_FLAG_TIME) ? JOB_LOG_TIME_BYTES : 0U;
    return output_length <= JOB_LOG_OUTPUT_BYTES &&
        result == (int)(JOB_LOG_HEADER_BYTES + output_length + extra);
}

/* "\nFinished: ... UTC" (or "Ended:") when a loaded log carries a time. */
static void job_log_write_time(const uint8_t *record)
{
    if (!(record[23] & JOB_LOG_FLAG_TIME)) return;
    uint32_t at = JOB_LOG_HEADER_BYTES + job_log_get_be32(record, 40);
    console_write_text((record[23] & JOB_LOG_FLAG_ENDED) ? "\nEnded:" : "\nFinished:");
    job_time_write(job_log_get_be32(record, at), job_log_get_be32(record, at + 4U));
    console_write_text(" UTC");
}

static int job_log_load_slot(uint32_t user_id, uint32_t slot,
                             uint8_t *record)
{
    char object_name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t object_name_length = job_log_name(user_id, slot, object_name);
    int result = object_store_get_as(0U, object_name, object_name_length,
                                     record, JOB_LOG_RECORD_MAX);
    return job_log_record_valid(record, result);
}

/* Read the pre-history single-log object so existing run disks retain access. */
static int job_log_load_legacy(uint32_t user_id, uint8_t *record)
{
    static const char prefix[] = "SYSTEM/JOB";
    uint32_t profile_id = user_id;
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t length = sizeof(prefix) - 1U;
    for (uint32_t i = 0; i < length; ++i) name[i] = prefix[i];
    char digits[10];
    uint32_t digit_count = 0;
    do {
        digits[digit_count++] = (char)('0' + user_id % 10U);
        user_id /= 10U;
    } while (user_id != 0 && digit_count < sizeof(digits));
    while (digit_count != 0) name[length++] = digits[--digit_count];
    (void)profile_id; /* the name already encodes the profile */
    int result = object_store_get_as(0U, name, length, record, JOB_LOG_RECORD_MAX);
    return job_log_record_valid(record, result);
}

static void job_log_display(uint32_t user_id, uint32_t requested_job_id)
{
    uint32_t found_slot = JOB_LOG_HISTORY_COUNT;
    uint32_t job_id = 0;
    if (job_queue_load(user_id) != 0) {
        console_write_bytes("Job history unavailable.\n", 25);
        return;
    }
    for (uint32_t i = 0; i < JOB_LOG_HISTORY_COUNT; ++i) {
        uint32_t slot = requested_job_id == 0
            ? (queued_job_next_log_slot + JOB_LOG_HISTORY_COUNT - 1U - i) %
                  JOB_LOG_HISTORY_COUNT
            : i;
        if (!job_log_load_slot(user_id, slot, job_log_scan_record)) continue;
        uint32_t candidate_id = job_log_get_be32(job_log_scan_record, 8);
        if (requested_job_id != 0 && candidate_id != requested_job_id) continue;
        job_id = candidate_id;
        found_slot = slot;
        break;
    }
    int loaded = found_slot < JOB_LOG_HISTORY_COUNT &&
        job_log_load_slot(user_id, found_slot, job_log_record);
    if (!loaded && job_log_load_legacy(user_id, job_log_record)) {
        uint32_t legacy_id = job_log_get_be32(job_log_record, 8);
        if (requested_job_id == 0 || requested_job_id == legacy_id) {
            job_id = legacy_id;
            loaded = 1;
        }
    }
    if (!loaded) {
        if (requested_job_id != 0 && job_index_report(user_id, requested_job_id))
            return;
        console_failure(OPEN400I_MSG_NOTFOUND, "Saved job log not found.\n");
        return;
    }
    uint32_t output_length = job_log_get_be32(job_log_record, 40);
    if (requested_job_id == 0) {
        static const char last_job[] = "Last completed job: ";
        console_write_bytes(last_job, sizeof(last_job) - 1U);
    } else {
        console_write_bytes("Job ", 4);
    }
    console_write_u32(job_id);
    console_write_bytes(" Program: ", 10);
    uint32_t name_length = 0;
    while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
           job_log_record[24U + name_length] != 0) ++name_length;
    console_write_bytes((const char *)(job_log_record + 24U), name_length);
    if (job_log_record[23] & JOB_LOG_FLAG_SCRIPT) console_write_text(" (script)");
    if (job_log_record[23] & JOB_LOG_FLAG_ENDED) {
        console_write_text(" Status: ENDED (did not run)");
    } else {
        console_write_bytes(" Exit status: 0x", 16);
        console_write_hex32(job_log_get_be32(job_log_record, 12));
    }
    job_log_write_time(job_log_record);
    console_write_bytes("\nJob output:\n", 13);
    console_write_bytes((const char *)(job_log_record + JOB_LOG_HEADER_BYTES),
                        output_length);
    if (job_log_record[23] & 2U)
        console_write_bytes("[output truncated at 2048 bytes]\n", 33);
    if (output_length == 0 ||
        job_log_record[JOB_LOG_HEADER_BYTES + output_length - 1U] != '\n')
        console_write_bytes("\n", 1);
}

static void job_log_history(uint32_t user_id)
{
    if (job_queue_load(user_id) != 0) {
        console_write_bytes("Job history unavailable.\n", 25);
        return;
    }
    uint32_t found = 0;
    uint32_t retained[JOB_LOG_HISTORY_COUNT] = {0};
    console_write_bytes("Retained jobs:\n", 15);
    for (uint32_t age = 0; age < JOB_LOG_HISTORY_COUNT; ++age) {
        uint32_t slot = (queued_job_next_log_slot + age) %
                        JOB_LOG_HISTORY_COUNT;
        if (!job_log_load_slot(user_id, slot, job_log_scan_record)) continue;
        uint32_t job_id = job_log_get_be32(job_log_scan_record, 8);
        console_write_bytes("  ", 2);
        console_write_u32(job_id);
        console_write_bytes(" ", 1);
        uint32_t name_length = 0;
        while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
               job_log_scan_record[24U + name_length] != 0) ++name_length;
        console_write_bytes((const char *)(job_log_scan_record + 24U),
                            name_length);
        if (job_log_scan_record[23] & JOB_LOG_FLAG_ENDED) {
            console_write_text(" ENDED");
        } else {
            console_write_bytes(" status=0x", 10);
            console_write_hex32(job_log_get_be32(job_log_scan_record, 12));
        }
        if (job_log_scan_record[23] & JOB_LOG_FLAG_TIME) {
            uint32_t at = JOB_LOG_HEADER_BYTES + job_log_get_be32(job_log_scan_record, 40);
            job_time_write(job_log_get_be32(job_log_scan_record, at),
                           job_log_get_be32(job_log_scan_record, at + 4U));
        }
        console_write_bytes("\n", 1);
        if (found < JOB_LOG_HISTORY_COUNT) retained[found] = job_id;
        ++found;
    }
    if (found == 0) console_write_bytes("  (none)\n", 9);

    /* Older jobs whose logs are gone but whose final state is indexed. */
    int count = job_index_load(user_id);
    uint32_t older = 0;
    for (int i = count - 1; i >= 0; --i) {
        uint32_t offset = JOB_INDEX_HEADER_BYTES + (uint32_t)i * JOB_INDEX_ENTRY_BYTES;
        uint32_t job_id = job_log_get_be32(job_index_record, offset);
        int has_log = 0;
        for (uint32_t r = 0; r < found && r < JOB_LOG_HISTORY_COUNT; ++r)
            if (retained[r] == job_id) has_log = 1;
        if (has_log) continue;
        if (older++ == 0) console_write_text("Earlier jobs (status only, newest first):\n");
        console_write_text("  ");
        console_write_u32(job_id);
        console_write_text(" ");
        uint32_t name_length = 0;
        while (name_length < OPEN400I_PROGRAM_NAME_BYTES - 1U &&
               job_index_record[offset + 12U + name_length] != 0) ++name_length;
        console_write_bytes((const char *)(job_index_record + offset + 12U), name_length);
        if (job_log_get_be32(job_index_record, offset + 8U) & JOB_LOG_FLAG_ENDED) {
            console_write_text(" ENDED");
        } else {
            console_write_text(" status=0x");
            console_write_hex32(job_log_get_be32(job_index_record, offset + 4U));
        }
        uint32_t date = job_log_get_be32(job_index_record, offset + JOB_INDEX_ENTRY_V1_BYTES);
        if (date != 0)
            job_time_write(date, job_log_get_be32(job_index_record,
                                                  offset + JOB_INDEX_ENTRY_V1_BYTES + 4U));
        console_write_text("\n");
    }
}

static void console_write_text(const char *text)
{
    uint64_t length = 0;
    while (text[length] != '\0') ++length;
    console_write_bytes(text, length);
}

/*
 * Prompts for a new password twice. Returns its length (4-64) on success, or 0
 * after explaining the problem. The prompt strings are matched by the
 * scripted QEMU checks in tools/qemu_console_check.py; keep them in step.
 */
static uint32_t console_read_new_password(char password[65], char confirmation[65])
{
    console_clear_bytes(password, 65);
    console_clear_bytes(confirmation, 65);
    console_write_text("New password (4-64 chars): ");
    uint32_t password_length = console_read_line(password, 65);
    console_write_text("Confirm new password: ");
    uint32_t confirmation_length = console_read_line(confirmation, 65);
    uint8_t difference = 0;
    uint32_t compare_length = password_length < confirmation_length
        ? password_length : confirmation_length;
    for (uint32_t i = 0; i < compare_length; ++i)
        difference |= (uint8_t)password[i] ^ (uint8_t)confirmation[i];
    console_clear_bytes(confirmation, 65);
    if (password_length < 4U || password_length > 64U ||
        password_length != confirmation_length || difference != 0) {
        console_write_text("Password mismatch or too short.\n");
        console_clear_bytes(password, 65);
        return 0;
    }
    return password_length;
}

/*
 * Explains a password-rule refusal from the profile store (see
 * OPEN400I_PASSWORD_* in open400i.h). Returns 1 if it printed a message.
 */
static int console_report_password_rule(int result)
{
    if (result == OPEN400I_PASSWORD_MATCHES_NAME) {
        console_failure(OPEN400I_MSG_INPUT, "Password must not be the profile name.\n");
        return 1;
    }
    if (result == OPEN400I_PASSWORD_UNCHANGED) {
        console_failure(OPEN400I_MSG_INPUT, "New password must differ from the current one.\n");
        return 1;
    }
    if (result == OPEN400I_PASSWORD_REUSED) {
        console_write_text("New password matches one of the last 3; choose another.\n");
        return 1;
    }
    if (result == OPEN400I_PASSWORD_TOO_SHORT) {
        console_failure(OPEN400I_MSG_INPUT, "Password must be at least ");
        console_write_u32(password_rule_min_length);
        console_write_text(" characters.\n");
        return 1;
    }
    if (result == OPEN400I_PASSWORD_NO_DIGIT) {
        console_failure(OPEN400I_MSG_INPUT, "Password must contain a digit.\n");
        return 1;
    }
    return 0;
}

/* Days since 1970-01-01 for a YYYYMMDD date (proleptic Gregorian). */
static uint32_t date_day_number(uint32_t yyyymmdd)
{
    uint32_t year = yyyymmdd / 10000U, month = yyyymmdd / 100U % 100U;
    uint32_t day = yyyymmdd % 100U;
    if (month <= 2U) --year;
    uint32_t era_year = year % 400U, era = year / 400U;
    uint32_t day_of_year = (153U * (month > 2U ? month - 3U : month + 9U) + 2U) / 5U + day - 1U;
    uint32_t day_of_era = era_year * 365U + era_year / 4U - era_year / 100U + day_of_year;
    return era * 146097U + day_of_era - 719468U;
}

/* Gives the profile store today's date, so new passwords are dated. */
static void signon_set_today(void)
{
    uint32_t date = 0, time = 0;
    job_time_now(&date, &time);
    profile_store_set_today(date);
}

/*
 * True, after saying so, when password expiry is on and the password is at
 * least that many days old. A password with no known date, or no clock,
 * never counts as old; the sign-on that finds no date starts its age.
 */
static int signon_password_too_old(const struct open400i_user_profile *profile)
{
    uint32_t today = 0, time = 0;
    if (password_rule_expire_days == 0 || profile->password_date == 0) return 0;
    job_time_now(&today, &time);
    if (today == 0 || today < profile->password_date) return 0;
    uint32_t age = date_day_number(today) - date_day_number(profile->password_date);
    if (age < password_rule_expire_days) return 0;
    console_write_text("Your password is ");
    console_write_u32(age);
    console_write_text(" days old; passwords expire after ");
    console_write_u32(password_rule_expire_days);
    console_write_text(" days.\n");
    return 1;
}

/*
 * After an administrator reset or CRTUSRPRF, the owner must pick a password
 * only they know before the session starts. Loops until a valid, different
 * password is saved; there is no way to skip it.
 */
static void signon_replace_expired_password(uint32_t index)
{
    char password[65];
    char confirmation[65];
    console_write_text("Password expired; choose a new password.\n");
    for (;;) {
        uint32_t length = console_read_new_password(password, confirmation);
        if (length == 0) continue;
        int result = profile_store_set_password(index, password, length,
                                                console_timebase());
        if (result != 0) {
            if (!console_report_password_rule(result))
                console_write_text("Could not save password.\n");
            console_clear_bytes(password, sizeof(password));
            continue;
        }
        console_clear_bytes(password, sizeof(password));
        console_write_text("Password changed.\n");
        audit_record(AUDIT_EVENT_PASSWORD, profile_store_get(index)->user_id, 0, 0U);
        return;
    }
}

/*
 * Local training sign-on. The menu lists every profile, refuses disabled ones,
 * counts bad passwords (non-administrators are disabled after
 * OPEN400I_PROFILE_MAX_FAILED_SIGNONS in a row), and forces expired passwords
 * to be replaced. A profile that has never had a password (the seeded
 * STUDENT, GUEST, and SECADM bootstrap profiles) gets one set here instead:
 * whoever reaches the console first chooses it, which is acceptable only for
 * a single-user learning VM.
 */
static const struct open400i_user_profile *boot_menu_select_profile(void)
{
    static const char heading[] =
        "Open400i training profiles\n";
    for (;;) {
        if (tn5250_active()) signon_screen(); /* hands its fields over as typed lines */
        console_write_bytes(heading, sizeof(heading) - 1U);
        uint32_t count = profile_store_count();
        for (uint32_t i = 0; i < count; ++i) {
            const struct open400i_user_profile *profile = profile_store_get(i);
            char choice = (char)('1' + i);
            uint32_t length = 0;
            while (length < sizeof(profile->name) && profile->name[length] != '\0')
                ++length;
            console_write_bytes("  ", 2);
            console_write_bytes(&choice, 1);
            console_write_bytes(") ", 2);
            console_write_bytes(profile->name, length);
            if ((profile->flags & OPEN400I_PROFILE_DISABLED) != 0U)
                console_write_text(" (disabled)");
            console_write_bytes("\n", 1);
        }
        console_write_text("Enter a profile name or its number.\n");
        console_write_bytes("Profile: ", 9);
        for (;;) {
            /*
             * A typed line, like a sign-on screen's user field. The number
             * shortcut stays for quick use and for the scripted checks.
             */
            char entry[12];
            signon_waiting = 1;
            sql_service_idle = 1;
            (void)console_read_command(entry, sizeof(entry));
            sql_service_idle = 0;
            signon_waiting = 0;
            if (entry[0] == (char)0x12) break; /* a 5250 session: its display */
            int found = -1;
            if (entry[0] >= '1' && entry[0] < (char)('1' + count) &&
                entry[1] == '\0')
                found = entry[0] - '1';
            else
                found = profile_store_find(entry);
            if (found >= 0) {
                uint32_t index = (uint32_t)found;
                const struct open400i_user_profile *profile = profile_store_get(index);
                console_write_bytes("Profile selected: ", 18);
                uint32_t length = 0;
                while (length < sizeof(profile->name) && profile->name[length] != '\0')
                    ++length;
                console_write_bytes(profile->name, length);
                console_write_bytes("\n", 1);
                if ((profile->flags & OPEN400I_PROFILE_DISABLED) != 0U) {
                    console_failure(OPEN400I_MSG_AUTH, "Profile is disabled; a security administrator must enable it.\n");
                    audit_record(AUDIT_EVENT_SIGNON_DISABLED, 0U, profile->name,
                                 profile->user_id);
                    break;
                }
                char password[65];
                console_clear_bytes(password, sizeof(password));
                signon_set_today();
                if (!profile_store_has_password(index)) {
                    char confirmation[65];
                    console_clear_bytes(confirmation, sizeof(confirmation));
                    for (;;) {
                        console_write_bytes("Set password (4-64 chars): ", 27);
                        uint32_t password_length = console_read_line(password,
                                                                      sizeof(password));
                        console_write_bytes("Confirm password: ", 18);
                        uint32_t confirmation_length = console_read_line(
                            confirmation, sizeof(confirmation));
                        if (password_length != confirmation_length ||
                            password_length < 4U || password_length > 64U) {
                            console_write_bytes("Password mismatch or too short.\n", 32);
                            console_clear_bytes(password, sizeof(password));
                            console_clear_bytes(confirmation, sizeof(confirmation));
                            continue;
                        }
                        uint8_t difference = 0;
                        for (uint32_t i = 0; i < password_length; ++i)
                            difference |= (uint8_t)password[i] ^
                                          (uint8_t)confirmation[i];
                        if (difference != 0) {
                            console_write_bytes("Password mismatch.\n", 19);
                            console_clear_bytes(password, sizeof(password));
                            console_clear_bytes(confirmation, sizeof(confirmation));
                            continue;
                        }
                        int result = profile_store_set_password(index, password,
                                password_length, console_timebase());
                        if (result != 0) {
                            if (!console_report_password_rule(result))
                                console_write_text("Could not save password.\n");
                            console_clear_bytes(password, sizeof(password));
                            console_clear_bytes(confirmation, sizeof(confirmation));
                            continue;
                        }
                        console_clear_bytes(confirmation, sizeof(confirmation));
                        audit_record(AUDIT_EVENT_PASSWORD, profile->user_id, 0, 0U);
                        break;
                    }
                } else {
                    console_write_bytes("Password: ", 10);
                    uint32_t password_length = console_read_line(password,
                                                                  sizeof(password));
                    if (!profile_store_authenticate(index, password,
                                                     password_length)) {
                        console_write_bytes("Invalid password.\n", 18);
                        console_clear_bytes(password, sizeof(password));
                        int lock = profile_store_record_signon(index, 0);
                        audit_record(AUDIT_EVENT_SIGNON_FAILED, 0U, profile->name,
                                     profile->user_id);
                        if (lock > 0) {
                            console_write_text("Profile disabled after repeated invalid passwords.\n");
                            audit_record(AUDIT_EVENT_LOCKED, 0U, profile->name,
                                         profile->user_id);
                        } else if (lock < 0) {
                            console_write_text("Could not record failed sign-on.\n");
                        }
                        signon_failure_delay(index);
                        break;
                    }
                    if (profile_store_record_signon(index, 1) < 0)
                        console_write_text("Could not reset failed sign-on count.\n");
                    if ((profile->flags & OPEN400I_PROFILE_PWDEXP) != 0U)
                        signon_replace_expired_password(index);
                    else if (signon_password_too_old(profile))
                        signon_replace_expired_password(index);
                }
                for (uint32_t i = 0; i < sizeof(password); ++i) password[i] = 0;
                audit_record(AUDIT_EVENT_SIGNON, profile->user_id, 0, 0U);
                console_session_profile = (int)index;
                menu_active = tn5250_active();
                signon_displays = 0;
                /* Re-fetch: the table entry is stable, but be explicit. */
                return profile_store_get(index);
            }
            console_failure(OPEN400I_MSG_INPUT, "Invalid profile.\n");
            break;
        }
    }
}

/* Asks for the signed-on profile's password until it is given. */
static void console_unlock(void)
{
    console_locking = 1;
    uint32_t index = (uint32_t)console_session_profile;
    const struct open400i_user_profile *profile = profile_store_get(index);
    int previous = tn5250_hint_masked(1);
    char password[65];
    for (;;) {
        console_lock_pending = 0;
        console_write_text("Console locked: a remote connection arrived while ");
        console_write_text(profile->name);
        console_write_text(" is signed on.\nPassword: ");
        uint32_t length = console_read_line(password, sizeof(password));
        int good = profile_store_authenticate(index, password, length);
        console_clear_bytes(password, sizeof(password));
        if (good) break;
        console_write_bytes("Invalid password.\n", 18);
        audit_record(AUDIT_EVENT_SIGNON_FAILED, 0U, profile->name, profile->user_id);
        int lock = profile_store_record_signon(index, 0);
        if (lock > 0) {
            /* A non-administrator is now disabled: end the session. */
            console_write_text("Profile disabled after repeated invalid passwords.\n");
            audit_record(AUDIT_EVENT_LOCKED, 0U, profile->name, profile->user_id);
            vscsi_close();
            console_write_text("Boot halted: the session ended.\n");
            net_remote_close();
            net_close();
            for (;;) __asm__ volatile("" ::: "memory");
        }
        signon_failure_delay(index);
    }
    (void)profile_store_record_signon(index, 1);
    console_write_text("Console unlocked.\n");
    tn5250_hint_masked(previous);
    console_locking = 0;
}

/*
 * SQL service (2026-12-10): TCP port 4400 takes up to NET_SERVICE_SLOTS
 * clients at once, each its own SQL session beside the console. A client
 * signs on with a profile name and password (the same checks, failure
 * counts and audit entries as the console's sign-on; the profile needs a
 * current password, set at the console), then sends one SQL statement per
 * line. After each statement's output comes "OK." or "FAILED OPNnnnn.";
 * QUIT ends the connection. Statements run with the profile's authority,
 * between console commands (sql_service_idle), and a transaction belongs
 * to its connection: it is rolled back when the connection closes. Like
 * the remote console, nothing is encrypted.
 *
 * While a command runs (2026-12-11) the service is still polled: at level 0
 * (console output) it takes new connections, greets them and reads lines;
 * at level 1 (between script steps, waits for a key or a delay inside a
 * command) it also signs on. A statement that arrives meanwhile waits, one
 * per connection, with a notice ("Waiting: ..."), and runs as soon as the
 * console is back at its command line (level 2); statements never run in
 * the middle of a command, whose files may be half changed.
 */
#define SQL_SERVICE_LINE 512U

struct sql_client {
    int stage;       /* 0 none, 1 profile name, 2 password, 3 signed on */
    int profile;     /* index, or -1 */
    uint32_t user_id;
    char line[SQL_SERVICE_LINE];
    uint32_t used;
    int too_long;
    uint8_t last;
    int waiting;     /* a complete line not handled yet (busy console) */
};

static uint32_t sql_service_waited; /* statements that had to wait, since boot */

static struct sql_client sql_clients[NET_SERVICE_SLOTS];

static uint32_t sql_service_session(uint32_t slot)
{
    return 0x40000000U | (slot + 1U);
}

static void sql_service_text(uint32_t slot, const char *text)
{
    uint32_t n = 0;
    while (text[n] != '\0') ++n;
    net_service_write(slot, text, n);
}

static void sql_service_end(uint32_t slot)
{
    struct sql_client *client = &sql_clients[slot];
    if (client->stage == 3) sql_session_end(sql_service_session(slot));
    console_clear_bytes(client->line, sizeof(client->line));
    client->stage = 0;
    client->profile = -1;
    client->used = 0;
    client->waiting = 0;
    client->too_long = 0;
}

static void sql_service_line(uint32_t slot)
{
    struct sql_client *client = &sql_clients[slot];
    client->line[client->used] = '\0';
    if (client->stage == 1) {
        client->profile = client->used != 0 ? profile_store_find(client->line) : -1;
        client->stage = 2;
        sql_service_text(slot, "Password: ");
        return;
    }
    if (client->stage == 2) {
        const struct open400i_user_profile *profile =
            client->profile >= 0 ? profile_store_get((uint32_t)client->profile) : 0;
        uint32_t index = (uint32_t)client->profile;
        signon_set_today();
        int good = profile != 0 && (profile->flags & OPEN400I_PROFILE_DISABLED) == 0U &&
                   profile_store_has_password(index) &&
                   profile_store_authenticate(index, client->line, client->used);
        console_clear_bytes(client->line, sizeof(client->line));
        if (!good) {
            if (profile != 0 && (profile->flags & OPEN400I_PROFILE_DISABLED) != 0U) {
                audit_record(AUDIT_EVENT_SIGNON_DISABLED, 0U, profile->name, profile->user_id);
            } else if (profile != 0 && profile_store_has_password(index)) {
                audit_record(AUDIT_EVENT_SIGNON_FAILED, 0U, profile->name, profile->user_id);
                if (profile_store_record_signon(index, 0) > 0)
                    audit_record(AUDIT_EVENT_LOCKED, 0U, profile->name, profile->user_id);
            }
            sql_service_text(slot, "Sign-on failed.\n");
            net_service_close(slot);
            sql_service_end(slot);
            return;
        }
        if ((profile->flags & OPEN400I_PROFILE_PWDEXP) != 0U || signon_password_too_old(profile)) {
            sql_service_text(slot, "The password has expired; change it at the console first.\n");
            net_service_close(slot);
            sql_service_end(slot);
            return;
        }
        (void)profile_store_record_signon(index, 1);
        audit_record(AUDIT_EVENT_SIGNON, profile->user_id, 0, 0U);
        client->user_id = profile->user_id;
        client->stage = 3;
        sql_service_text(slot, "Signed on as ");
        sql_service_text(slot, profile->name);
        sql_service_text(slot, ". One SQL statement per line; QUIT ends.\n");
        return;
    }
    if (client->used == 0) return;
    if (command_equals(client->line, "QUIT")) {
        sql_service_text(slot, "Bye.\n");
        net_service_close(slot);
        sql_service_end(slot);
        return;
    }
    failure_message_id = 0;
    int ok;
    if (client->too_long) {
        sql_service_text(slot, "The statement is longer than 511 characters.\n");
        failure_message_id = OPEN400I_MSG_TOOLONG;
        ok = 0;
    } else {
        sql_service_output = (int)slot;
        ok = sql_execute(client->user_id, sql_service_session(slot), client->line);
        sql_service_output = -1;
    }
    if (ok) {
        sql_service_text(slot, "OK.\n");
        return;
    }
    char id[16] = "FAILED OPN0000.";
    uint32_t number = failure_message_id != 0 ? failure_message_id : OPEN400I_MSG_FAILED;
    for (uint32_t i = 0; i < 4U; ++i) {
        id[13U - i] = (char)('0' + number % 10U);
        number /= 10U;
    }
    sql_service_text(slot, id);
    sql_service_text(slot, "\n");
}

/* A complete line is handled at this level: sign-on from 1, statements at 2. */
static int sql_service_ready(const struct sql_client *client, int level)
{
    return level >= 2 || (level == 1 && client->stage != 3);
}

static void sql_service_poll(int level)
{
    static int busy;
    if (busy) return;
    busy = 1;
    for (uint32_t slot = 0; slot < NET_SERVICE_SLOTS; ++slot) {
        struct sql_client *client = &sql_clients[slot];
        uint8_t ip[4];
        int event = net_service_event(slot, ip);
        if ((event & 2) != 0 || (client->stage != 0 && !net_service_connected(slot)))
            sql_service_end(slot);
        if ((event & 1) != 0 && net_service_connected(slot)) {
            sql_service_end(slot);
            client->stage = 1;
            sql_service_text(slot, "Open400i SQL service\nProfile: ");
        }
        if (client->waiting && client->stage != 0 && sql_service_ready(client, level)) {
            sql_service_line(slot);
            client->used = 0;
            client->too_long = 0;
            client->waiting = 0;
        }
        uint8_t byte = 0;
        while (client->stage != 0 && !client->waiting && net_service_read(slot, &byte)) {
            uint8_t previous = client->last;
            client->last = byte;
            if (byte == '\n' && previous == '\r') continue;
            if (byte == '\r' || byte == '\n') {
                if (!sql_service_ready(client, level)) {
                    /* The console is busy: the line waits (and the rest
                     * stays in the connection's receive buffer). */
                    client->waiting = 1;
                    if (client->stage == 3 && client->used != 0) {
                        ++sql_service_waited;
                        sql_service_text(slot, "Waiting: the system is running a command; "
                                               "the statement runs when it ends.\n");
                    }
                    break;
                }
                sql_service_line(slot);
                client->used = 0;
                client->too_long = 0;
                continue;
            }
            if (client->used + 1U < SQL_SERVICE_LINE) client->line[client->used++] = (char)byte;
            else client->too_long = 1;
        }
    }
    busy = 0;
}

/* The service while a command runs: at most every 20 ms (see above). */
static void sql_service_tick(int level)
{
    static uint64_t next;
    if (sql_service_output >= 0 || sql_service_idle) return;
    uint64_t now = console_timebase();
    if (now < next) return;
    next = now + open400i_timebase_hz / 50U;
    net_poll();
    sql_service_poll(level);
}

static int command_equals(const char *left, const char *right)
{
    uint32_t i = 0;
    while (left[i] != '\0' && right[i] != '\0') {
        char a = left[i], b = right[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return 0;
        ++i;
    }
    return left[i] == '\0' && right[i] == '\0';
}

static const char *command_argument(const char *command, const char *keyword)
{
    uint32_t i = 0;
    while (keyword[i] != '\0') {
        char a = command[i], b = keyword[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return 0;
        ++i;
    }
    if (command[i] == '\0') return command + i;
    if (command[i] != ' ') return 0;
    return command + i + 1U;
}

static int parse_job_id(const char *text, uint32_t *job_id)
{
    while (*text == ' ') ++text;
    if (*text == '\0' || job_id == 0) return 0;
    uint32_t value = 0;
    uint32_t digits = 0;
    while (*text >= '0' && *text <= '9') {
        uint32_t digit = (uint32_t)(*text - '0');
        if (value > (UINT32_MAX - digit) / 10U) return 0;
        value = value * 10U + digit;
        ++digits;
        ++text;
    }
    while (*text == ' ') ++text;
    if (digits == 0 || *text != '\0' || value == 0) return 0;
    *job_id = value;
    return 1;
}

/* A private marker object records that this user created a library namespace. */
static int make_library_marker(const char *library, uint32_t library_length,
                               char *marker, uint32_t *marker_length)
{
    if (library == 0 || marker == 0 || marker_length == 0 ||
        library_length == 0 || library_length > 15U ||
        library_length + 5U >= OPEN400I_OBJECT_NAME_BYTES) return 0;
    for (uint32_t i = 0; i < library_length; ++i) {
        if (library[i] == '/' || library[i] == ' ') return 0;
        marker[i] = library[i];
    }
    marker[library_length] = '/';
    marker[library_length + 1U] = '_';
    marker[library_length + 2U] = 'L';
    marker[library_length + 3U] = 'I';
    marker[library_length + 4U] = 'B';
    marker[library_length + 5U] = '\0';
    *marker_length = library_length + 5U;
    return 1;
}

static int library_exists_for_user(uint32_t user_id, const char *library,
                                   uint32_t library_length)
{
    char marker[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t marker_length = 0;
    uint8_t value[12];
    static const char signature[8] = {'O','4','L','I','B','0','0','1'};
    if (!make_library_marker(library, library_length, marker, &marker_length))
        return 0;
    int result = object_store_get_as(user_id, marker, marker_length,
                                     value, sizeof(value));
    if (result != (int)sizeof(value)) return 0;
    for (uint32_t i = 0; i < sizeof(signature); ++i)
        if (value[i] != (uint8_t)signature[i]) return 0;
    return job_log_get_be32(value, 8) == user_id;
}

static int is_library_marker(const char *name, uint32_t length)
{
    return length >= 5U && name[length - 5U] == '/' &&
           name[length - 4U] == '_' && name[length - 3U] == 'L' &&
           name[length - 2U] == 'I' && name[length - 1U] == 'B';
}

/*
 * SYSTEM/ holds kernel bookkeeping (profile table, per-profile job queues and
 * logs). Console commands never create, change, or delete names there, and
 * CRTLIB refuses the name so nobody can claim the namespace.
 */
static int is_system_library(const char *name, uint32_t length)
{
    static const char system[] = "SYSTEM";
    if (length < 6U || (length > 6U && name[6] != '/')) return 0;
    for (uint32_t i = 0; i < 6U; ++i) {
        char c = name[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (c != system[i]) return 0;
    }
    return 1;
}

static void build_library_signature(uint8_t signature[12], uint32_t owner_id)
{
    static const char magic[8] = {'O','4','L','I','B','0','0','1'};
    for (uint32_t i = 0; i < sizeof(magic); ++i) signature[i] = (uint8_t)magic[i];
    job_log_put_be32(signature, 8, owner_id);
}

/*
 * Set by the object commands below on their success path only, so a script
 * can tell that a command it ran failed (and MONMSG can react). Commands
 * still print their own messages; the console ignores this flag.
 */
static int command_completed;

static void command_create_library(uint32_t user_id, const char *arguments)
{
    while (*arguments == ' ') ++arguments;
    uint32_t library_length = 0;
    while (arguments[library_length] != '\0' && arguments[library_length] != ' ')
        ++library_length;
    if (library_length == 0 || arguments[library_length] != '\0') {
        console_failure(OPEN400I_MSG_INPUT, "Usage: CRTLIB name\n");
        return;
    }
    char marker[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t marker_length = 0;
    if (!make_library_marker(arguments, library_length, marker,
                              &marker_length)) {
        console_failure(OPEN400I_MSG_INPUT, "Invalid library name.\n");
        return;
    }
    if (is_system_library(arguments, library_length)) {
        console_failure(OPEN400I_MSG_AUTH, "Library name SYSTEM is reserved for the kernel.\n");
        return;
    }
    if (library_exists_for_user(user_id, arguments, library_length)) {
        console_failure(OPEN400I_MSG_EXISTS, "Library already exists.\n");
        return;
    }
    uint8_t signature[12];
    build_library_signature(signature, user_id);
    if (object_store_put_as(user_id, marker, marker_length,
                            signature, sizeof(signature)) != 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Library creation failed.\n");
        return;
    }
    command_completed = 1;
    console_write_bytes("Library created.\n", 17);
}

static void command_work_libraries(uint32_t user_id,
                                   uint8_t *objects, uint32_t capacity)
{
    int count = object_store_list_as(user_id, objects, capacity);
    if (count < 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Library list failed.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Owned libraries:\n");
    for (int i = 0; i < count; ++i) {
        const char *name = (const char *)(objects +
            (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
        uint32_t length = 0;
        while (length < OPEN400I_OBJECT_NAME_BYTES && name[length] != '\0')
            ++length;
        if (!is_library_marker(name, length) ||
            !library_exists_for_user(user_id, name, length - 5U)) continue;
        console_write_bytes("  ", 2);
        console_write_bytes(name, length - 5U);
        console_write_bytes("\n", 1);
    }
}

static void command_create_object(uint32_t user_id, const char *arguments)
{
    while (*arguments == ' ') ++arguments;
    const char *name = arguments;
    uint32_t name_length = 0;
    while (arguments[name_length] != '\0' && arguments[name_length] != ' ')
        ++name_length;
    if (name_length == 0 || name_length > OPEN400I_OBJECT_NAME_BYTES ||
        arguments[name_length] == '\0') {
        console_failure(OPEN400I_MSG_INPUT, "Usage: CRTOBJ library/name text\n");
        return;
    }
    uint32_t library_length = 0;
    while (library_length < name_length && name[library_length] != '/')
        ++library_length;
    uint32_t existing_owner = 0;
    if (library_length == name_length ||
        (!library_exists_for_user(user_id, name, library_length) &&
         object_store_get_owner(name, name_length, &existing_owner) != 0)) {
        /* In another profile's library only existing objects can be replaced. */
        console_failure(OPEN400I_MSG_NOTFOUND, "Library not found or access denied.\n");
        return;
    }
    const char *value = arguments + name_length;
    while (*value == ' ') ++value;
    uint32_t value_length = 0;
    while (value[value_length] != '\0') ++value_length;
    int result = object_store_put_as(user_id, name, name_length, value,
                                     value_length);
    if (result == 0) {
        command_completed = 1;
        console_write_bytes("Object created or replaced.\n", 28);
    } else {
        console_failure(OPEN400I_MSG_STORAGE, "Object creation failed.\n");
    }
}

/*
 * ADDLINE library/name text: appends a line to an object you can read and
 * write, so multi-line values such as command scripts (which may be longer
 * than one console line) can be built step by step. A missing object is
 * created, as with CRTOBJ.
 */
static void command_add_line(uint32_t user_id, const char *arguments)
{
    while (*arguments == ' ') ++arguments;
    const char *name = arguments;
    uint32_t name_length = 0;
    while (arguments[name_length] != '\0' && arguments[name_length] != ' ')
        ++name_length;
    if (name_length == 0 || name_length > OPEN400I_OBJECT_NAME_BYTES ||
        arguments[name_length] == '\0') {
        console_failure(OPEN400I_MSG_INPUT, "Usage: ADDLINE library/name text\n");
        return;
    }
    uint32_t library_length = 0;
    while (library_length < name_length && name[library_length] != '/')
        ++library_length;
    uint32_t existing_owner = 0;
    if (library_length == name_length ||
        (!library_exists_for_user(user_id, name, library_length) &&
         object_store_get_owner(name, name_length, &existing_owner) != 0)) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Library not found or access denied.\n");
        return;
    }
    const char *text = arguments + name_length;
    while (*text == ' ') ++text;
    int existing = object_store_get_as(user_id, name, name_length,
                                       object_display_buffer,
                                       sizeof(object_display_buffer));
    if (existing == -2) existing = 0;
    if (existing < 0) {
        console_failure_result(existing, "Object read failed or access denied.\n");
        return;
    }
    uint32_t length = (uint32_t)existing;
    if (length != 0 && object_display_buffer[length - 1U] != '\n')
        object_display_buffer[length++] = '\n';
    for (; *text != '\0'; ++text) {
        if (length + 1U >= sizeof(object_display_buffer)) {
            console_failure(OPEN400I_MSG_TOOLONG, "Object would exceed 16384 bytes; line not added.\n");
            return;
        }
        object_display_buffer[length++] = (uint8_t)*text;
    }
    object_display_buffer[length++] = '\n';
    if (object_store_put_as(user_id, name, name_length, object_display_buffer,
                            length) != 0) {
        console_failure(OPEN400I_MSG_AUTH, "Line not added (no authority or storage error).\n");
        return;
    }
    command_completed = 1;
    console_write_text("Line added; object is ");
    console_write_u32(length);
    console_write_text(" bytes.\n");
}

static void command_display_object(uint32_t user_id, const char *name)
{
    while (*name == ' ') ++name;
    uint32_t name_length = 0;
    while (name[name_length] != '\0' && name[name_length] != ' ')
        ++name_length;
    if (name_length == 0 || name_length > OPEN400I_OBJECT_NAME_BYTES ||
        name[name_length] != '\0') {
        console_failure(OPEN400I_MSG_INPUT, "Usage: DSPOBJ library/name\n");
        return;
    }
    int result = object_store_get_as(user_id, name, name_length,
                                     object_display_buffer,
                                     sizeof(object_display_buffer));
    if (result < 0) {
        console_failure_result(result, "Object read failed or access denied.\n");
        return;
    }
    command_completed = 1;
    console_write_bytes((const char *)object_display_buffer, (uint32_t)result);
    if (result == 0 || object_display_buffer[result - 1] != '\n')
        console_write_bytes("\n", 1);
}

/* Authenticated self-service password change; admins can also use CHGUSRPRF. */
static void command_change_password(uint32_t user_id)
{
    int found = profile_store_find_user(user_id);
    if (found < 0) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Profile not found.\n");
        return;
    }
    uint32_t profile_index = (uint32_t)found;

    char current[65];
    char password[65];
    char confirmation[65];
    console_clear_bytes(current, sizeof(current));
    console_write_bytes("Current password: ", 18);
    uint32_t current_length = console_read_line(current, sizeof(current));
    if (!profile_store_authenticate(profile_index, current, current_length)) {
        console_failure(OPEN400I_MSG_AUTH, "Invalid current password.\n");
        goto cleanup;
    }

    for (;;) {
        uint32_t password_length = console_read_new_password(password, confirmation);
        if (password_length == 0) continue;
        int result = profile_store_set_password(profile_index, password,
                                                password_length, console_timebase());
        if (result != 0) {
            if (!console_report_password_rule(result))
                console_write_text("Could not save password.\n");
            console_clear_bytes(password, sizeof(password));
            continue;
        }
        console_write_bytes("Password changed.\n", 18);
        audit_record(AUDIT_EVENT_PASSWORD, user_id, 0, 0U);
        break;
    }

cleanup:
    console_clear_bytes(current, sizeof(current));
    console_clear_bytes(password, sizeof(password));
    console_clear_bytes(confirmation, sizeof(confirmation));
}

/*
 * Copies the next blank-separated word, upper-cased, into token. Returns the
 * word length, or 0 at the end of input. Words longer than the buffer are
 * reported as capacity so callers can reject them.
 */
static uint32_t command_next_token(const char **cursor, char *token,
                                   uint32_t capacity)
{
    const char *p = *cursor;
    while (*p == ' ') ++p;
    uint32_t length = 0;
    while (*p != '\0' && *p != ' ') {
        char c = *p++;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (length + 1U < capacity) token[length] = c;
        ++length;
    }
    if (length >= capacity) length = capacity;
    else token[length] = '\0';
    if (capacity > 0) token[capacity - 1U] = '\0';
    *cursor = p;
    return length;
}

static void console_write_padded(const char *text, uint32_t width)
{
    uint32_t length = 0;
    while (text[length] != '\0') ++length;
    console_write_bytes(text, length);
    while (length++ < width) console_write_bytes(" ", 1);
}

static void console_write_u32_padded(uint32_t value, uint32_t width)
{
    char digits[10];
    uint32_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0 && count < sizeof(digits));
    for (uint32_t i = 0; i < count; ++i)
        console_write_bytes(&digits[count - 1U - i], 1);
    while (count++ < width) console_write_bytes(" ", 1);
}

/* Profile-administration commands need an enabled security administrator. */
static int command_require_admin(uint32_t user_id)
{
    if (profile_store_is_admin(user_id)) return 1;
    console_failure(OPEN400I_MSG_AUTH, "Not authorized: security administrator required.\n");
    return 0;
}

/* Resolves a profile-name argument; prints why when it cannot. */
static int command_profile_argument(const char **cursor)
{
    char name[10];
    uint32_t length = command_next_token(cursor, name, sizeof(name));
    if (length == 0 || length > 8U) {
        console_failure(OPEN400I_MSG_INPUT, "Profile name must be 1-8 characters.\n");
        return -22;
    }
    int index = profile_store_find(name);
    if (index < 0) console_failure(OPEN400I_MSG_NOTFOUND, "Profile not found.\n");
    return index;
}

/* WRKUSRPRF: any signed-on profile may list names, IDs, and status. */
static void command_work_profiles(void)
{
    console_write_text("User profiles:\n");
    console_write_text("  NAME      USER   GROUP  CLASS   STATUS    PASSWORD\n");
    for (uint32_t i = 0; i < profile_store_count(); ++i) {
        const struct open400i_user_profile *profile = profile_store_get(i);
        console_write_text("  ");
        console_write_padded(profile->name, 10);
        console_write_u32_padded(profile->user_id, 7);
        console_write_u32_padded(profile->group_id, 7);
        console_write_padded((profile->flags & OPEN400I_PROFILE_SECADM) != 0U
                             ? "SECADM" : "USER", 8);
        console_write_padded((profile->flags & OPEN400I_PROFILE_DISABLED) != 0U
                             ? "DISABLED" : "ENABLED", 10);
        if (profile_store_has_password(i) != 1)
            console_write_text("NOT SET");
        else if ((profile->flags & OPEN400I_PROFILE_PWDEXP) != 0U)
            console_write_text("EXPIRED");
        else
            console_write_text("SET");
        console_write_text("\n");
    }
    console_write_text("Next new user ID: ");
    console_write_u32(profile_store_next_user_id());
    console_write_text("\n");
}

/* Writes a YYYYMMDD date as YYYY-MM-DD. */
static void console_write_date(uint32_t yyyymmdd)
{
    char text[10];
    uint32_t year = yyyymmdd / 10000U;
    for (uint32_t i = 0; i < 4U; ++i) {
        text[3U - i] = (char)('0' + year % 10U);
        year /= 10U;
    }
    text[4] = '-';
    clock_two_digits(text + 5, yyyymmdd / 100U % 100U);
    text[7] = '-';
    clock_two_digits(text + 8, yyyymmdd % 100U);
    console_write_bytes(text, sizeof(text));
}

/*
 * DSPUSRPRF [name]: one profile in detail. Anyone may display their own;
 * security administrators may display any.
 */
static void command_display_profile(uint32_t user_id, const char *arguments)
{
    const char *cursor = arguments;
    while (*cursor == ' ') ++cursor;
    int index;
    if (*cursor == '\0') {
        index = profile_store_find_user(user_id);
        if (index < 0) {
            console_failure(OPEN400I_MSG_NOTFOUND, "Profile not found.\n");
            return;
        }
    } else {
        index = command_profile_argument(&cursor);
        if (index < 0) return;
        if (profile_store_get((uint32_t)index)->user_id != user_id &&
            !command_require_admin(user_id)) return;
    }
    const struct open400i_user_profile *profile = profile_store_get((uint32_t)index);
    console_write_text("Profile ");
    console_write_text(profile->name);
    console_write_text(":\n  User ID: ");
    console_write_u32(profile->user_id);
    console_write_text(", group ");
    console_write_u32(profile->group_id);
    console_write_text("\n  Class: ");
    console_write_text((profile->flags & OPEN400I_PROFILE_SECADM) != 0U
                       ? "security administrator" : "user");
    console_write_text("\n  Status: ");
    console_write_text((profile->flags & OPEN400I_PROFILE_DISABLED) != 0U
                       ? "disabled" : "enabled");
    console_write_text("\n  Failed sign-ons in a row: ");
    console_write_u32(profile->failed_signons);
    console_write_text("\n  Password: ");
    if (profile_store_has_password((uint32_t)index) != 1) {
        console_write_text("not set\n");
    } else {
        console_write_text((profile->flags & OPEN400I_PROFILE_PWDEXP) != 0U
                           ? "set, must be replaced at next sign-on" : "set");
        console_write_text("\n  Password set on: ");
        if (profile->password_date == 0) {
            console_write_text("not known\n");
        } else {
            console_write_date(profile->password_date);
            console_write_text("\n");
            uint32_t today = 0, time = 0;
            job_time_now(&today, &time);
            if (password_rule_expire_days != 0 && today >= profile->password_date) {
                uint32_t age = date_day_number(today) -
                               date_day_number(profile->password_date);
                console_write_text("  Password expires: ");
                if (age >= password_rule_expire_days) {
                    console_write_text("now (at next sign-on)\n");
                } else {
                    console_write_text("in ");
                    console_write_u32(password_rule_expire_days - age);
                    console_write_text(" day(s)\n");
                }
            }
        }
    }
    console_write_text("  Objects owned: ");
    console_write_u32((uint32_t)object_store_count_owned(profile->user_id));
    console_write_text("\n");
}

/*
 * Commands that write several objects run as one object-store transaction
 * (2026-12-14): after a crash either all of their writes are there or
 * none. command_transaction_end() reports a transaction that failed.
 */
/* Ends a command's transaction; says so if its writes were not kept. */
static void command_transaction_end(void)
{
    if (object_store_transaction_end() != 0)
        console_failure(OPEN400I_MSG_STORAGE,
                        "Storage error: this command's changes were not kept.\n");
}

/* CRTUSRPRF name [GROUP n] [SECADM] -- the initial password starts expired. */
static void command_create_profile_body(uint32_t user_id, const char *arguments);

static void command_create_profile(uint32_t user_id, const char *arguments)
{
    object_store_transaction_begin();
    command_create_profile_body(user_id, arguments);
    command_transaction_end();
}

static void command_create_profile_body(uint32_t user_id, const char *arguments)
{
    if (!command_require_admin(user_id)) return;
    const char *cursor = arguments;
    char name[10];
    char word[10];
    uint32_t name_length = command_next_token(&cursor, name, sizeof(name));
    uint32_t group_id = OPEN400I_DEFAULT_GROUP_ID;
    uint32_t flags = 0;
    int valid = name_length > 0 && name_length <= 8U &&
                name[0] >= 'A' && name[0] <= 'Z';
    for (uint32_t i = 1; valid && i < name_length; ++i)
        valid = (name[i] >= 'A' && name[i] <= 'Z') ||
                (name[i] >= '0' && name[i] <= '9') || name[i] == '_';
    for (;;) {
        uint32_t length = command_next_token(&cursor, word, sizeof(word));
        if (length == 0) break;
        if (command_equals(word, "SECADM")) {
            flags |= OPEN400I_PROFILE_SECADM;
        } else if (command_equals(word, "GROUP")) {
            char number[10];
            uint32_t number_length = command_next_token(&cursor, number, sizeof(number));
            uint32_t value = 0;
            if (number_length == 0 || number_length > 5U ||
                !parse_job_id(number, &value) || value > UINT16_MAX) valid = 0;
            else group_id = value;
        } else {
            valid = 0;
        }
    }
    if (!valid) {
        console_write_text("Usage: CRTUSRPRF name [GROUP n] [SECADM]\n"
                           "Names start with A-Z and use A-Z, 0-9, or _ (max 8).\n");
        return;
    }
    if (profile_store_find(name) >= 0) {
        console_failure(OPEN400I_MSG_EXISTS, "Profile already exists.\n");
        return;
    }
    if (profile_store_count() >= OPEN400I_MAX_USER_PROFILES) {
        console_failure(OPEN400I_MSG_FULL, "Profile table is full.\n");
        return;
    }
    char password[65];
    char confirmation[65];
    console_write_text("Initial password; the user must change it at first sign-on.\n");
    uint32_t password_length = console_read_new_password(password, confirmation);
    if (password_length == 0) {
        console_write_text("Profile not created.\n");
        return;
    }
    int result = profile_store_create(name, group_id, flags, password,
                                      password_length, console_timebase());
    console_clear_bytes(password, sizeof(password));
    if (result < 0) {
        if (console_report_password_rule(result))
            ; /* the rule was explained */
        else if (result == -22)
            console_failure(OPEN400I_MSG_INPUT, "Profile names start with A-Z and use A-Z, 0-9, or _ (AUTL is reserved).\n");
        else
            console_write_text("Could not save profile.\n");
        console_write_text("Profile not created.\n");
        return;
    }
    const struct open400i_user_profile *profile = profile_store_get((uint32_t)result);
    console_write_text("Profile ");
    console_write_text(profile->name);
    console_write_text(" created with user ID ");
    console_write_u32(profile->user_id);
    console_write_text(".\n");
    audit_record(AUDIT_EVENT_CRTUSRPRF, user_id, profile->name, profile->user_id);
}

/* CHGUSRPRF name RESETPWD|ENABLE|DISABLE */
static void command_change_profile_body(uint32_t user_id, const char *arguments);

static void command_change_profile(uint32_t user_id, const char *arguments)
{
    object_store_transaction_begin();
    command_change_profile_body(user_id, arguments);
    command_transaction_end();
}

static void command_change_profile_body(uint32_t user_id, const char *arguments)
{
    if (!command_require_admin(user_id)) return;
    const char *cursor = arguments;
    int index = command_profile_argument(&cursor);
    if (index < 0) return;
    char action[10];
    char extra[2];
    uint32_t action_length = command_next_token(&cursor, action, sizeof(action));
    if (action_length == 0 || action_length >= sizeof(action) ||
        command_next_token(&cursor, extra, sizeof(extra)) != 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: CHGUSRPRF name RESETPWD|ENABLE|DISABLE\n");
        return;
    }
    const struct open400i_user_profile *profile = profile_store_get((uint32_t)index);
    int self = profile->user_id == user_id;
    int result;
    if (command_equals(action, "RESETPWD")) {
        if (self) {
            console_write_text("Use CHGPWD to change your own password.\n");
            return;
        }
        char password[65];
        char confirmation[65];
        console_write_text("Temporary password; the user must change it at next sign-on.\n");
        uint32_t length = console_read_new_password(password, confirmation);
        if (length == 0) {
            console_write_text("Password not reset.\n");
            return;
        }
        result = profile_store_reset_password((uint32_t)index, password, length,
                                              console_timebase());
        console_clear_bytes(password, sizeof(password));
        if (result == 0) {
            console_write_text("Password reset; it expires at next sign-on.\n");
            audit_record(AUDIT_EVENT_RESETPWD, user_id, profile->name, profile->user_id);
        }
    } else if (command_equals(action, "ENABLE")) {
        result = profile_store_set_enabled((uint32_t)index, 1);
        if (result == 0) {
            console_write_text("Profile enabled.\n");
            audit_record(AUDIT_EVENT_ENABLE, user_id, profile->name, profile->user_id);
        }
    } else if (command_equals(action, "DISABLE")) {
        if (self) {
            console_write_text("You cannot disable your own profile.\n");
            return;
        }
        result = profile_store_set_enabled((uint32_t)index, 0);
        if (result == 0) {
            console_write_text("Profile disabled.\n");
            audit_record(AUDIT_EVENT_DISABLE, user_id, profile->name, profile->user_id);
        }
    } else {
        console_failure(OPEN400I_MSG_INPUT, "Usage: CHGUSRPRF name RESETPWD|ENABLE|DISABLE\n");
        return;
    }
    if (result == -16)
        console_failure(OPEN400I_MSG_INPUT, "Refused: at least one enabled security administrator must remain.\n");
    else if (console_report_password_rule(result))
        console_write_text("Password not reset.\n");
    else if (result != 0)
        console_write_text("Could not save profile.\n");
}

/* Returns the length of a NUL-terminated list entry name. */
static uint32_t object_entry_length(const uint8_t *objects, uint32_t index)
{
    const char *name = (const char *)(objects +
        index * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
    uint32_t length = 0;
    while (length < OPEN400I_OBJECT_NAME_BYTES && name[length] != '\0') ++length;
    return length;
}

/* True when canonical (upper-case) name lies in library `library`. */
static int name_in_library(const char *name, uint32_t length,
                           const char *library, uint32_t library_length)
{
    if (length <= library_length || name[library_length] != '/') return 0;
    for (uint32_t i = 0; i < library_length; ++i) {
        char c = library[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (name[i] != c) return 0;
    }
    return 1;
}

/*
 * Parses "library/name" for DLTOBJ and CHGOBJOWN, refusing kernel and
 * library-marker names. Returns the name length or 0 after printing why.
 */
static uint32_t command_object_name(const char **cursor, char *name)
{
    const char *p = *cursor;
    while (*p == ' ') ++p;
    uint32_t length = 0;
    while (p[length] != '\0' && p[length] != ' ') {
        if (length + 1U >= OPEN400I_OBJECT_NAME_BYTES) {
            console_failure(OPEN400I_MSG_TOOLONG, "Object name is too long.\n");
            return 0;
        }
        name[length] = p[length];
        ++length;
    }
    name[length] = '\0';
    *cursor = p + length;
    uint32_t slash = 0;
    while (slash < length && name[slash] != '/') ++slash;
    if (length == 0 || slash == 0 || slash + 1U >= length) {
        console_failure(OPEN400I_MSG_INPUT, "Give the object as library/name.\n");
        return 0;
    }
    if (is_system_library(name, length)) {
        console_write_text("Objects in library SYSTEM belong to the kernel.\n");
        return 0;
    }
    if (is_library_marker(name, length)) {
        console_write_text("That name is a library marker; use DLTLIB.\n");
        return 0;
    }
    return length;
}

/* DLTOBJ library/name: the owner, or a security administrator, may delete. */
static void command_delete_object_body(uint32_t user_id, const char *arguments);

static void command_delete_object(uint32_t user_id, const char *arguments)
{
    object_store_transaction_begin();
    command_delete_object_body(user_id, arguments);
    command_transaction_end();
}

static void command_delete_object_body(uint32_t user_id, const char *arguments)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    const char *cursor = arguments;
    uint32_t length = command_object_name(&cursor, name);
    if (length == 0) return;
    while (*cursor == ' ') ++cursor;
    if (*cursor != '\0') {
        console_failure(OPEN400I_MSG_INPUT, "Usage: DLTOBJ library/name\n");
        return;
    }
    uint32_t owner = 0;
    int result = object_store_get_owner(name, length, &owner);
    if (result == -2 || result == -22) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Object not found.\n");
        return;
    }
    if (result != 0) {
        console_write_text("Object store error.\n");
        return;
    }
    if (owner != user_id && !profile_store_is_admin(user_id)) {
        console_failure(OPEN400I_MSG_AUTH, "Not authorized: only the owner or a security administrator can delete it.\n");
        return;
    }
    result = record_file_before_delete(name, length);
    if (result == -26) {
        console_failure(OPEN400I_MSG_INPUT, "Logical files are built over this file; delete them first (DSPDBR lists them).\n");
        return;
    }
    if (result != 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Could not update the physical file of this logical file.\n");
        return;
    }
    if (object_store_delete_as(0U, name, length) != 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Object deletion failed.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Object deleted.\n");
}

/*
 * DLTLIB name: the library must be empty, counting objects of every owner,
 * so deleting it never strands someone else's objects in a namespace that no
 * longer exists.
 */
static void command_delete_library_body(uint32_t user_id, const char *arguments, uint8_t *objects, uint32_t capacity);

static void command_delete_library(uint32_t user_id, const char *arguments, uint8_t *objects, uint32_t capacity)
{
    object_store_transaction_begin();
    command_delete_library_body(user_id, arguments, objects, capacity);
    command_transaction_end();
}

static void command_delete_library_body(uint32_t user_id, const char *arguments, uint8_t *objects, uint32_t capacity)
{
    while (*arguments == ' ') ++arguments;
    uint32_t library_length = 0;
    while (arguments[library_length] != '\0' && arguments[library_length] != ' ')
        ++library_length;
    char marker[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t marker_length = 0;
    if (library_length == 0 || arguments[library_length] != '\0' ||
        !make_library_marker(arguments, library_length, marker, &marker_length)) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: DLTLIB name\n");
        return;
    }
    if (is_system_library(arguments, library_length)) {
        console_write_text("Library SYSTEM belongs to the kernel.\n");
        return;
    }
    uint32_t owner = 0;
    if (object_store_get_owner(marker, marker_length, &owner) != 0 ||
        !library_exists_for_user(owner, arguments, library_length)) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Library not found.\n");
        return;
    }
    if (owner != user_id && !profile_store_is_admin(user_id)) {
        console_failure(OPEN400I_MSG_AUTH, "Not authorized: only the owner or a security administrator can delete it.\n");
        return;
    }
    int count = object_store_list(objects, capacity);
    if (count < 0) {
        console_write_text("Object store error.\n");
        return;
    }
    uint32_t contents = 0;
    for (int i = 0; i < count; ++i) {
        const char *name = (const char *)(objects +
            (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
        uint32_t length = object_entry_length(objects, (uint32_t)i);
        if (name_in_library(name, length, arguments, library_length) &&
            !is_library_marker(name, length)) ++contents;
    }
    if (contents != 0) {
        console_failure(OPEN400I_MSG_NOTEMPTY, "Library is not empty: ");
        console_write_u32(contents);
        console_write_text(" object(s). Delete them first.\n");
        return;
    }
    if (object_store_delete_as(0U, marker, marker_length) != 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Library deletion failed.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Library deleted.\n");
}

/* CHGOBJOWN library/name profile: the owner or a security administrator. */
static void command_change_object_owner(uint32_t user_id, const char *arguments)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    const char *cursor = arguments;
    uint32_t length = command_object_name(&cursor, name);
    if (length == 0) return;
    char profile_name[10];
    char extra[2];
    uint32_t profile_length = command_next_token(&cursor, profile_name,
                                                 sizeof(profile_name));
    if (profile_length == 0 || profile_length > 8U ||
        command_next_token(&cursor, extra, sizeof(extra)) != 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: CHGOBJOWN library/name profile\n");
        return;
    }
    uint32_t owner = 0;
    if (object_store_get_owner(name, length, &owner) != 0) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Object not found.\n");
        return;
    }
    if (owner != user_id && !profile_store_is_admin(user_id)) {
        console_failure(OPEN400I_MSG_AUTH, "Not authorized: only the owner or a security administrator can transfer it.\n");
        return;
    }
    int target = profile_store_find(profile_name);
    if (target < 0) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Profile not found.\n");
        return;
    }
    uint32_t new_owner = profile_store_get((uint32_t)target)->user_id;
    if (new_owner == owner) {
        console_write_text("That profile already owns the object.\n");
        return;
    }
    if (object_store_reassign(name, length, new_owner, 0, 0) != 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Ownership change failed.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Ownership changed.\n");
}

/* Prints the owning profile's name, or marks kernel and retired owners. */
static void console_write_owner(uint32_t owner_id, uint32_t width)
{
    if (owner_id == 0) {
        console_write_padded("*KERNEL", width);
        return;
    }
    int index = profile_store_find_user(owner_id);
    if (index >= 0) {
        console_write_padded(profile_store_get((uint32_t)index)->name, width);
        return;
    }
    /* A deleted profile's ID is never reused, so this marks an orphan. */
    console_write_text("*RETIRED:");
    console_write_u32_padded(owner_id, width > 9U ? width - 9U : 0U);
}

/*
 * GRTOBJAUT library/name *PUBLIC|*GROUP|profile [*USE|*CHANGE] and
 * RVKOBJAUT library/name *PUBLIC|*GROUP|profile: the owner or a security
 * administrator. *USE lets others read (and list) the object; *CHANGE also
 * lets members of the object's group, or the named profile, replace its
 * value. *PUBLIC *CHANGE is not offered. Revoking *GROUP removes both read
 * and change. A profile name gives that profile a private authority
 * (2026-12-06, audited); unlike IBM i there is no private *EXCLUDE, so a
 * private authority can only add access.
 */
static void console_write_list_name(const char *name);

static void command_object_authority_body(uint32_t user_id, const char *arguments, int grant);

static void command_object_authority(uint32_t user_id, const char *arguments, int grant)
{
    object_store_transaction_begin();
    command_object_authority_body(user_id, arguments, grant);
    command_transaction_end();
}

static void command_object_authority_body(uint32_t user_id, const char *arguments, int grant)
{
    static const char grant_usage[] =
        "Usage: GRTOBJAUT library/name *PUBLIC|*GROUP|profile [*USE|*CHANGE] or AUTL(list)\n";
    static const char revoke_usage[] = "Usage: RVKOBJAUT library/name *PUBLIC|*GROUP|profile|AUTL\n";
    char name[OPEN400I_OBJECT_NAME_BYTES];
    const char *cursor = arguments;
    uint32_t length = command_object_name(&cursor, name);
    if (length == 0) return;
    char who[20], level[10], extra[2];
    uint32_t who_length = command_next_token(&cursor, who, sizeof(who));
    /* AUTL(name) secures the object with a list; RVKOBJAUT obj AUTL releases it. */
    int is_list = 0;
    char list_name[11] = {0};
    uint32_t list_length = 0;
    if (who_length >= 4U && (who[0] == 'A' || who[0] == 'a') &&
        (who[1] == 'U' || who[1] == 'u') && (who[2] == 'T' || who[2] == 't') &&
        (who[3] == 'L' || who[3] == 'l')) {
        if (!grant && who_length == 4U) {
            is_list = 1;
        } else if (grant && who_length >= 7U && who_length <= 16U && who[4] == '(' &&
                   who[who_length - 1U] == ')') {
            is_list = 1;
            for (uint32_t n = 5; n + 1U < who_length; ++n) list_name[list_length++] = who[n];
            list_name[list_length] = '\0';
        }
    }
    if (is_list) {
        uint32_t owner = 0, group = 0, flags = 0;
        if (command_next_token(&cursor, extra, sizeof(extra)) != 0) {
            console_write_text(grant ? grant_usage : revoke_usage);
            return;
        }
        if (object_store_get_authority(name, length, &owner, &group, &flags) != 0) {
            console_failure(OPEN400I_MSG_NOTFOUND, "Object not found.\n");
            return;
        }
        if (owner != user_id && !profile_store_is_admin(user_id)) {
            console_failure(OPEN400I_MSG_AUTH, "Not authorized: only the owner or a security administrator can change authority.\n");
            return;
        }
        /* The audit entry names the list (first 8 characters), also on release. */
        const char *current = 0;
        if (!grant && object_store_get_autl(name, length, &current) == 0) {
            while (list_length < 10U && current[list_length] != ' ') {
                list_name[list_length] = current[list_length];
                ++list_length;
            }
            list_name[list_length] = '\0';
            list_length = 0;
        }
        int result = object_store_set_autl(name, length, list_name, list_length);
        if (result == -2) { console_failure(OPEN400I_MSG_NOTFOUND, "Authorization list not found.\n"); return; }
        if (result == -61) { console_failure(OPEN400I_MSG_NODATA, "The object is not secured by a list.\n"); return; }
        if (result == -28) { console_failure(OPEN400I_MSG_FULL, "Private authority table is full (64 entries).\n"); return; }
        if (result != 0) { console_failure(OPEN400I_MSG_STORAGE, "Authority change failed.\n"); return; }
        audit_record(AUDIT_EVENT_SECAUTL, user_id, list_name, grant ? 1U : 0U);
        command_completed = 1;
        console_write_text(grant ? "Object secured by the authorization list.\n"
                                 : "Object released from its authorization list.\n");
        return;
    }
    uint32_t level_length = grant ? command_next_token(&cursor, level, sizeof(level)) : 0U;
    int is_public = who_length != 0 && command_equals(who, "*PUBLIC");
    int is_group = who_length != 0 && command_equals(who, "*GROUP");
    int change = level_length != 0 && command_equals(level, "*CHANGE");
    int profile_index = -1;
    if (who_length != 0 && who[0] != '*' && who_length < 9U)
        profile_index = profile_store_find(who);
    if (who_length != 0 && who[0] != '*' && profile_index < 0 &&
        (level_length == 0 || change || command_equals(level, "*USE")) &&
        command_next_token(&cursor, extra, sizeof(extra)) == 0) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Profile not found.\n");
        return;
    }
    if ((!is_public && !is_group && profile_index < 0) ||
        (level_length != 0 && !change && !command_equals(level, "*USE")) ||
        command_next_token(&cursor, extra, sizeof(extra)) != 0) {
        console_write_text(grant ? grant_usage : revoke_usage);
        return;
    }
    if (is_public && change) {
        console_failure(OPEN400I_MSG_INPUT, "*PUBLIC *CHANGE is not supported; use *GROUP *CHANGE.\n");
        return;
    }
    uint32_t owner = 0, group = 0, flags = 0;
    if (object_store_get_authority(name, length, &owner, &group, &flags) != 0) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Object not found.\n");
        return;
    }
    if (owner != user_id && !profile_store_is_admin(user_id)) {
        console_failure(OPEN400I_MSG_AUTH, "Not authorized: only the owner or a security administrator can change authority.\n");
        return;
    }
    int result;
    if (profile_index >= 0) {
        const struct open400i_user_profile *target = profile_store_get((uint32_t)profile_index);
        if (target->user_id == owner) {
            console_write_text("The owner always has full authority.\n");
            return;
        }
        result = object_store_set_private(name, length, target->user_id,
                                          grant ? (change ? 2U : 1U) : 0U);
        if (result == -61) {
            console_failure(OPEN400I_MSG_NODATA, "That profile has no private authority to the object.\n");
            return;
        }
        if (result == -28) {
            console_failure(OPEN400I_MSG_FULL, "Private authority table is full (64 entries).\n");
            return;
        }
        if (result == 0)
            audit_record(grant ? AUDIT_EVENT_GRTPRVAUT : AUDIT_EVENT_RVKPRVAUT,
                         user_id, target->name, grant ? (change ? 2U : 1U) : 0U);
    } else if (is_public) {
        result = object_store_set_public_read_as(0U, name, length, grant);
    } else if (grant && change) {
        result = object_store_set_group_change_as(0U, name, length, 1);
    } else if (grant) {
        /* *GROUP *USE: read only, so drop a change grant if there was one. */
        result = object_store_set_group_read_as(0U, name, length, 1);
        if (result == 0) result = object_store_set_group_change_as(0U, name, length, 0);
    } else {
        result = object_store_set_group_change_as(0U, name, length, 0);
        if (result == 0) result = object_store_set_group_read_as(0U, name, length, 0);
    }
    if (result != 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Authority change failed.\n");
        return;
    }
    command_completed = 1;
    console_write_text(grant ? "Authority granted.\n" : "Authority revoked.\n");
}

/* DSPOBJAUT library/name: anyone who can read the object, or an administrator. */
static void command_display_object_authority(uint32_t user_id, const char *arguments)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    const char *cursor = arguments;
    uint32_t length = command_object_name(&cursor, name);
    if (length == 0) return;
    uint32_t owner = 0, group = 0, flags = 0;
    if (object_store_get_authority(name, length, &owner, &group, &flags) != 0 ||
        (!profile_store_is_admin(user_id) &&
         object_store_get_as(user_id, name, length, object_display_buffer,
                             sizeof(object_display_buffer)) < 0)) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Object not found or access denied.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Object authority:\n  Owner:   ");
    console_write_owner(owner, 0);
    console_write_text("\n  Group:   ");
    console_write_u32(group);
    console_write_text("\n  *PUBLIC  ");
    console_write_text((flags & 1U) != 0U ? "*USE" : "*EXCLUDE");
    console_write_text("\n  *GROUP   ");
    console_write_text((flags & 4U) != 0U ? "*CHANGE"
                       : (flags & 2U) != 0U ? "*USE" : "*EXCLUDE");
    console_write_text("\n");
    uint32_t private_user = 0, private_level = 0;
    for (uint32_t i = 0;
         object_store_get_private(name, length, i, &private_user, &private_level) == 0; ++i) {
        console_write_text("  ");
        console_write_owner(private_user, 9U);
        console_write_text(private_level == 2U ? "*CHANGE (private)\n" : "*USE (private)\n");
    }
    const char *list = 0;
    if (object_store_get_autl(name, length, &list) == 0) {
        console_write_text("  Authorization list: ");
        console_write_list_name(list);
        console_write_text("\n");
    }
}

/*
 * WRKOBJ lists objects the signed-on profile can read, with owner and size.
 * WRKOBJ *ALL (security administrators) lists every object, including the
 * kernel's SYSTEM/ bookkeeping and objects whose owner profile was deleted.
 * Library markers are shown by WRKLIB, not here.
 */
static void command_work_objects(uint32_t user_id, const char *arguments,
                                 uint8_t *objects, uint32_t capacity)
{
    char option[6];
    char extra[2];
    const char *cursor = arguments;
    uint32_t option_length = command_next_token(&cursor, option, sizeof(option));
    int all = 0;
    if (option_length != 0) {
        if (!command_equals(option, "*ALL") ||
            command_next_token(&cursor, extra, sizeof(extra)) != 0) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: WRKOBJ [*ALL]\n");
            return;
        }
        if (!command_require_admin(user_id)) return;
        all = 1;
    }
    int count = all ? object_store_list(objects, capacity)
                    : object_store_list_as(user_id, objects, capacity);
    if (count < 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Object list failed.\n");
        return;
    }
    command_completed = 1;
    console_write_text(all ? "All objects:\n" : "Readable objects:\n");
    console_write_text("  OBJECT                          OWNER          SIZE\n");
    uint32_t shown = 0;
    for (int i = 0; i < count; ++i) {
        const char *name = (const char *)(objects +
            (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
        uint32_t length = object_entry_length(objects, (uint32_t)i);
        if (is_library_marker(name, length)) continue;
        uint32_t owner = 0;
        if (object_store_get_owner(name, length, &owner) != 0) continue;
        char padded[OPEN400I_OBJECT_NAME_BYTES + 1U];
        for (uint32_t n = 0; n < length; ++n) padded[n] = name[n];
        padded[length] = '\0';
        console_write_text("  ");
        console_write_padded(padded, 32);
        console_write_owner(owner, 15);
        console_write_u32(job_log_get_be32(objects,
            (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES + 32U));
        console_write_text("\n");
        ++shown;
    }
    if (shown == 0) console_write_text("  (none)\n");
}

/*
 * DLTUSRPRF name [DLTOBJ | CHGOWN profile]
 *
 * Objects the profile owns fall in three groups. Kernel bookkeeping under
 * SYSTEM/ (its job queue and job logs) is always deleted: pending jobs and
 * logs mean nothing without the profile. Libraries and other objects must be
 * dealt with explicitly: with no option the command refuses, DLTOBJ deletes
 * them, and CHGOWN gives them to another profile. Every check runs before the
 * first change. Each object change is its own atomic record and the profile
 * entry is removed last, so after a crash or storage error the profile still
 * exists and running the same command again finishes the job.
 */
static void command_delete_profile_body(uint32_t user_id, const char *arguments, uint8_t *objects, uint32_t capacity);

static void command_delete_profile(uint32_t user_id, const char *arguments, uint8_t *objects, uint32_t capacity)
{
    object_store_transaction_begin();
    command_delete_profile_body(user_id, arguments, objects, capacity);
    command_transaction_end();
}

static void command_delete_profile_body(uint32_t user_id, const char *arguments, uint8_t *objects, uint32_t capacity)
{
    if (!command_require_admin(user_id)) return;
    const char *cursor = arguments;
    int index = command_profile_argument(&cursor);
    if (index < 0) return;
    char option[10];
    char target_name[10];
    char extra[2];
    int delete_objects = 0;
    int target_index = -1;
    uint32_t option_length = command_next_token(&cursor, option, sizeof(option));
    if (option_length != 0 && command_equals(option, "DLTOBJ")) {
        delete_objects = 1;
    } else if (option_length != 0 && command_equals(option, "CHGOWN")) {
        uint32_t target_length = command_next_token(&cursor, target_name,
                                                    sizeof(target_name));
        if (target_length == 0 || target_length > 8U) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: DLTUSRPRF name [DLTOBJ | CHGOWN profile]\n");
            return;
        }
        target_index = profile_store_find(target_name);
        if (target_index < 0) {
            console_failure(OPEN400I_MSG_NOTFOUND, "New owner profile not found.\n");
            return;
        }
        if (target_index == index) {
            console_failure(OPEN400I_MSG_INPUT, "The new owner must be a different profile.\n");
            return;
        }
    } else if (option_length != 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: DLTUSRPRF name [DLTOBJ | CHGOWN profile]\n");
        return;
    }
    if (command_next_token(&cursor, extra, sizeof(extra)) != 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: DLTUSRPRF name [DLTOBJ | CHGOWN profile]\n");
        return;
    }
    const struct open400i_user_profile *profile = profile_store_get((uint32_t)index);
    if (profile->user_id == user_id) {
        console_write_text("You cannot delete your own profile.\n");
        return;
    }
    if (profile_store_is_last_admin((uint32_t)index)) {
        console_failure(OPEN400I_MSG_INPUT, "Refused: at least one enabled security administrator must remain.\n");
        return;
    }
    uint32_t deleted_id = profile->user_id;
    char deleted_name[9];
    for (uint32_t i = 0; i < sizeof(deleted_name); ++i) deleted_name[i] = profile->name[i];
    uint32_t new_owner = target_index >= 0
        ? profile_store_get((uint32_t)target_index)->user_id : 0U;

    /* Survey: classify every object this profile owns. */
    int count = object_store_list(objects, capacity);
    if (count < 0) {
        console_write_text("Object store error.\n");
        return;
    }
    uint32_t user_objects = 0;
    for (int i = 0; i < count; ++i) {
        const char *name = (const char *)(objects +
            (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
        uint32_t length = object_entry_length(objects, (uint32_t)i);
        uint32_t owner = 0;
        if (object_store_get_owner(name, length, &owner) != 0) {
            console_write_text("Object store error.\n");
            return;
        }
        if (owner != deleted_id || is_system_library(name, length)) continue;
        ++user_objects;
        /* DLTOBJ must not delete a library that still holds others' objects. */
        if (delete_objects && is_library_marker(name, length)) {
            for (int j = 0; j < count; ++j) {
                const char *other = (const char *)(objects +
                    (uint32_t)j * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
                uint32_t other_length = object_entry_length(objects, (uint32_t)j);
                uint32_t other_owner = 0;
                if (!name_in_library(other, other_length, name, length - 5U) ||
                    is_library_marker(other, other_length) ||
                    object_store_get_owner(other, other_length, &other_owner) != 0 ||
                    other_owner == deleted_id) continue;
                console_write_text("Refused: library ");
                console_write_bytes(name, length - 5U);
                console_write_text(" holds objects owned by other profiles; use CHGOWN.\n");
                return;
            }
        }
    }
    if (user_objects != 0 && !delete_objects && target_index < 0) {
        console_write_text("Refused: the profile owns ");
        console_write_u32(user_objects);
        console_write_text(" object(s). Use DLTUSRPRF name DLTOBJ or DLTUSRPRF name CHGOWN profile.\n");
        return;
    }

    /*
     * Act. Ordinary objects go before library markers so that, if DLTOBJ is
     * interrupted, no surviving object sits in an already-deleted library.
     */
    uint32_t moved = 0, deleted = 0, bookkeeping = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < count; ++i) {
            const char *name = (const char *)(objects +
                (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
            uint32_t length = object_entry_length(objects, (uint32_t)i);
            uint32_t owner = 0;
            if (object_store_get_owner(name, length, &owner) != 0 ||
                owner != deleted_id) continue;
            int marker = is_library_marker(name, length);
            if ((pass == 0) == (marker != 0)) continue;
            int result;
            if (is_system_library(name, length)) {
                result = object_store_delete_as(0U, name, length);
                if (result == 0) ++bookkeeping;
            } else if (delete_objects) {
                result = object_store_delete_as(0U, name, length);
                if (result == 0) ++deleted;
            } else if (marker) {
                /* The marker's value names its owner; change both together. */
                uint8_t signature[12];
                build_library_signature(signature, new_owner);
                result = object_store_reassign(name, length, new_owner,
                                               signature, sizeof(signature));
                if (result == 0) ++moved;
            } else {
                result = object_store_reassign(name, length, new_owner, 0, 0);
                if (result == 0) ++moved;
            }
            if (result != 0) {
                console_write_text("Storage error; the profile was kept. Run the same DLTUSRPRF again to finish.\n");
                return;
            }
        }
    }
    if (object_store_revoke_user(deleted_id) != 0) {
        console_write_text("Storage error; the profile was kept. Run the same DLTUSRPRF again to finish.\n");
        return;
    }
    if (profile_store_delete((uint32_t)index) != 0) {
        console_write_text("Could not save profile.\n");
        return;
    }
    console_write_text("Profile deleted; user ID ");
    console_write_u32(deleted_id);
    console_write_text(" is retired.\n");
    audit_record(AUDIT_EVENT_DLTUSRPRF, user_id, deleted_name, deleted_id);
    if (moved != 0) {
        console_write_u32(moved);
        console_write_text(" object(s) transferred to ");
        console_write_text(target_name);
        console_write_text(".\n");
    }
    if (deleted != 0) {
        console_write_u32(deleted);
        console_write_text(" object(s) deleted.\n");
    }
    if (bookkeeping != 0) {
        console_write_u32(bookkeeping);
        console_write_text(" job queue/log object(s) discarded.\n");
    }
}

/*
 * Per-profile message queues, SYSTEM/MSGQ<user-id>, attributed to the
 * recipient (so DLTUSRPRF discards them) and reachable only by the kernel.
 * Record: "O4MSGQ01", count, then MSGQ_MAX entries of
 *   flags (bit 0 = read), sender user ID, sender name[8], text[80],
 * then an FNV-1a checksum. A full queue drops its oldest read message;
 * if every message is unread, a *SYSTEM notice (sender 0) replaces the
 * oldest unread *SYSTEM notice, and any other send is refused, so a
 * stream of job-completion notices never pushes out messages from people.
 */
#define MSGQ_MAX 8U
#define MSGQ_TEXT_BYTES 80U
#define MSGQ_HEADER_BYTES 12U
#define MSGQ_ENTRY_BYTES (16U + MSGQ_TEXT_BYTES)
#define MSGQ_FLAG_READ 1U
#define MSGQ_FLAG_BREAK 2U /* SNDBRKMSG (2026-12-13): shown at once */
struct message_entry {
    uint32_t flags;
    uint32_t sender_id;
    char sender_name[8];
    char text[MSGQ_TEXT_BYTES];
};
static struct message_entry messages[MSGQ_MAX];
static uint32_t message_count;
static uint8_t msgq_record[MSGQ_HEADER_BYTES + MSGQ_MAX * MSGQ_ENTRY_BYTES + 4U];

static uint32_t msgq_name(uint32_t user_id, char *name)
{
    static const char prefix[] = "SYSTEM/MSGQ";
    uint32_t length = sizeof(prefix) - 1U;
    for (uint32_t i = 0; i < length; ++i) name[i] = prefix[i];
    char digits[10];
    uint32_t digit_count = 0;
    do {
        digits[digit_count++] = (char)('0' + user_id % 10U);
        user_id /= 10U;
    } while (user_id != 0 && digit_count < sizeof(digits));
    while (digit_count != 0) name[length++] = digits[--digit_count];
    name[length] = '\0';
    return length;
}

/* Loads a queue into `messages`; a missing queue is empty. */
static int msgq_load(uint32_t user_id)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t name_length = msgq_name(user_id, name);
    message_count = 0;
    int result = object_store_get_as(0U, name, name_length, msgq_record,
                                     sizeof(msgq_record));
    if (result == -2) return 0;
    static const char magic[8] = {'O','4','M','S','G','Q','0','1'};
    if (result < (int)(MSGQ_HEADER_BYTES + 4U)) return -1;
    for (uint32_t i = 0; i < 8U; ++i)
        if (msgq_record[i] != (uint8_t)magic[i]) return -1;
    uint32_t count = job_log_get_be32(msgq_record, 8);
    uint32_t body = MSGQ_HEADER_BYTES + count * MSGQ_ENTRY_BYTES;
    if (count > MSGQ_MAX || result != (int)(body + 4U) ||
        job_log_get_be32(msgq_record, body) != job_queue_checksum(msgq_record, body))
        return -1;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = msgq_record + MSGQ_HEADER_BYTES + i * MSGQ_ENTRY_BYTES;
        messages[i].flags = job_log_get_be32(entry, 0);
        messages[i].sender_id = job_log_get_be32(entry, 4);
        for (uint32_t n = 0; n < 8U; ++n) messages[i].sender_name[n] = (char)entry[8U + n];
        for (uint32_t n = 0; n < MSGQ_TEXT_BYTES; ++n) messages[i].text[n] = (char)entry[16U + n];
        messages[i].text[MSGQ_TEXT_BYTES - 1U] = '\0';
    }
    message_count = count;
    return 0;
}

static int msgq_save(uint32_t user_id)
{
    uint32_t body = MSGQ_HEADER_BYTES + message_count * MSGQ_ENTRY_BYTES;
    static const char magic[8] = {'O','4','M','S','G','Q','0','1'};
    for (uint32_t i = 0; i < sizeof(msgq_record); ++i) msgq_record[i] = 0;
    for (uint32_t i = 0; i < 8U; ++i) msgq_record[i] = (uint8_t)magic[i];
    job_log_put_be32(msgq_record, 8, message_count);
    for (uint32_t i = 0; i < message_count; ++i) {
        uint8_t *entry = msgq_record + MSGQ_HEADER_BYTES + i * MSGQ_ENTRY_BYTES;
        job_log_put_be32(entry, 0, messages[i].flags);
        job_log_put_be32(entry, 4, messages[i].sender_id);
        for (uint32_t n = 0; n < 8U; ++n) entry[8U + n] = (uint8_t)messages[i].sender_name[n];
        for (uint32_t n = 0; n < MSGQ_TEXT_BYTES; ++n) entry[16U + n] = (uint8_t)messages[i].text[n];
    }
    job_log_put_be32(msgq_record, body, job_queue_checksum(msgq_record, body));
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t name_length = msgq_name(user_id, name);
    return object_store_put_owned(user_id, name, name_length, msgq_record, body + 4U);
}

static void copy_message_entry(struct message_entry *target,
                               const struct message_entry *source)
{
    target->flags = source->flags;
    target->sender_id = source->sender_id;
    for (uint32_t n = 0; n < 8U; ++n) target->sender_name[n] = source->sender_name[n];
    for (uint32_t n = 0; n < MSGQ_TEXT_BYTES; ++n) target->text[n] = source->text[n];
}

/*
 * Returns 0, -28 when the queue holds MSGQ_MAX unread messages (and, for a
 * *SYSTEM notice, none of them is an older *SYSTEM notice), or an error.
 */
static int msgq_send_flags(uint32_t to_id, uint32_t from_id, const char *text,
                           uint32_t flags);

static int msgq_send(uint32_t to_id, uint32_t from_id, const char *text)
{
    return msgq_send_flags(to_id, from_id, text, 0U);
}

static int msgq_send_flags(uint32_t to_id, uint32_t from_id, const char *text,
                           uint32_t flags)
{
    if (msgq_load(to_id) != 0) return -5;
    if (message_count == MSGQ_MAX) {
        uint32_t victim = MSGQ_MAX;
        for (uint32_t i = 0; i < message_count && victim == MSGQ_MAX; ++i)
            if ((messages[i].flags & MSGQ_FLAG_READ) != 0U) victim = i;
        for (uint32_t i = 0; from_id == 0 && i < message_count && victim == MSGQ_MAX; ++i)
            if (messages[i].sender_id == 0) victim = i;
        if (victim == MSGQ_MAX) return -28;
        for (uint32_t i = victim + 1U; i < message_count; ++i)
            copy_message_entry(&messages[i - 1U], &messages[i]);
        --message_count;
    }
    struct message_entry *entry = &messages[message_count];
    entry->flags = flags;
    entry->sender_id = from_id;
    for (uint32_t n = 0; n < 8U; ++n) entry->sender_name[n] = 0;
    int sender = profile_store_find_user(from_id);
    if (from_id == 0) {
        /* The kernel itself (job completion notices). */
        entry->sender_name[0] = '*'; entry->sender_name[1] = 'S';
        entry->sender_name[2] = 'Y'; entry->sender_name[3] = 'S';
        entry->sender_name[4] = 'T'; entry->sender_name[5] = 'E';
        entry->sender_name[6] = 'M';
    } else if (sender >= 0) {
        const char *sender_name = profile_store_get((uint32_t)sender)->name;
        for (uint32_t n = 0; n < 8U && sender_name[n] != '\0'; ++n)
            entry->sender_name[n] = sender_name[n];
    }
    uint32_t length = 0;
    for (; length + 1U < MSGQ_TEXT_BYTES && text[length] != '\0'; ++length)
        entry->text[length] = text[length];
    for (uint32_t n = length; n < MSGQ_TEXT_BYTES; ++n) entry->text[n] = '\0';
    ++message_count;
    return msgq_save(to_id);
}

static uint32_t msgq_unread(uint32_t user_id)
{
    if (msgq_load(user_id) != 0) return 0;
    uint32_t unread = 0;
    for (uint32_t i = 0; i < message_count; ++i)
        if ((messages[i].flags & MSGQ_FLAG_READ) == 0U) ++unread;
    return unread;
}

/*
 * Break messages (2026-12-13): SNDBRKMSG stores the message with the break
 * flag. If its profile is signed on at the console, the console shows it as
 * soon as it next waits for a command or a key (console_show_breaks), and
 * otherwise right after that profile's next sign-on; either way it is then
 * marked read. break_generation counts break messages sent; each session
 * looks again when it differs from its break_seen (2026-12-14).
 */
static uint32_t break_generation; /* counts break messages sent */
static uint32_t break_seen;       /* this session's last look (per session) */
static uint32_t menu_user_id(void);

static void console_show_breaks(void)
{
    if (break_seen == break_generation) return;
    break_seen = break_generation;
    uint32_t user = menu_user_id();
    if (user == 0 || msgq_load(user) != 0) return;
    int changed = 0;
    for (uint32_t i = 0; i < message_count; ++i) {
        if ((messages[i].flags & (MSGQ_FLAG_BREAK | MSGQ_FLAG_READ)) != MSGQ_FLAG_BREAK) continue;
        char sender[9];
        for (uint32_t n = 0; n < 8U; ++n) sender[n] = messages[i].sender_name[n];
        sender[8] = '\0';
        console_write_text("\n*** Break message from ");
        console_write_text(sender[0] != '\0' ? sender : "*RETIRED");
        console_write_text(": ");
        console_write_text(messages[i].text);
        console_write_text(" ***\n");
        messages[i].flags |= MSGQ_FLAG_READ;
        changed = 1;
    }
    if (changed) (void)msgq_save(user);
}

static int msgq_send_break;

/* Prints why a send failed; returns 1 on success. */
static int msgq_send_reporting(uint32_t to_id, const char *to_name,
                               uint32_t from_id, const char *text)
{
    int result = msgq_send_flags(to_id, from_id, text, msgq_send_break ? MSGQ_FLAG_BREAK : 0U);
    if (result == 0 && msgq_send_break) ++break_generation; /* every session looks */
    if (result == 0) return 1;
    console_write_text(result == -28 ? "Message queue full (all unread) for "
                                     : "Could not save message for ");
    console_write_text(to_name);
    console_write_text(".\n");
    return 0;
}

/* Appends text to buffer[*length], keeping room for the final NUL. */
static void text_append(char *buffer, uint32_t capacity, uint32_t *length,
                        const char *text)
{
    while (*text != '\0' && *length + 1U < capacity)
        buffer[(*length)++] = *text++;
    buffer[*length] = '\0';
}

static void text_append_u32(char *buffer, uint32_t capacity, uint32_t *length,
                            uint32_t value)
{
    char digits[11];
    uint32_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0);
    char text[11];
    for (uint32_t i = 0; i < count; ++i) text[i] = digits[count - 1U - i];
    text[count] = '\0';
    text_append(buffer, capacity, length, text);
}

static void text_append_hex32(char *buffer, uint32_t capacity, uint32_t *length,
                              uint32_t value)
{
    char text[9];
    for (uint32_t i = 0; i < 8U; ++i) {
        uint32_t nibble = (value >> ((7U - i) * 4U)) & 0xFU;
        text[i] = (char)(nibble < 10U ? '0' + nibble : 'A' + nibble - 10U);
    }
    text[8] = '\0';
    text_append(buffer, capacity, length, text);
}

/*
 * Leaves a completion notice from *SYSTEM in the submitter's message queue
 * when a submitted (SBMJOB) job finishes, so it is seen at the next sign-on
 * even if the job ran unattended. A full queue does not affect the job; it is
 * only reported on the console.
 */
static void job_notify_completion(uint32_t user_id, uint32_t job_id,
                                  const char *job_name, int exit_valid,
                                  uint32_t status)
{
    char text[MSGQ_TEXT_BYTES];
    uint32_t length = 0;
    text_append(text, sizeof(text), &length, "Job ");
    text_append_u32(text, sizeof(text), &length, job_id);
    text_append(text, sizeof(text), &length, " (");
    text_append(text, sizeof(text), &length, job_name);
    text_append(text, sizeof(text), &length, exit_valid
        ? ") completed, exit status 0x" : ") failed, code 0x");
    text_append_hex32(text, sizeof(text), &length, status);
    text_append(text, sizeof(text), &length, ".");
    if (msgq_send(user_id, 0, text) != 0)
        console_write_text("Completion message not saved (message queue full or invalid).\n");
}

/*
 * SNDMSG TOUSR(profile) text  or  SNDMSG TOUSR(*ALL) text.
 * Returns 1 when the arguments used TOUSR (handled), 0 otherwise so a script
 * can treat plain "SNDMSG text" as a line for its job log.
 * SNDBRKMSG (2026-12-13) takes the same arguments and sends break messages.
 */
static int command_send_message_kind(uint32_t user_id, const char *arguments);

static int command_send_message(uint32_t user_id, const char *arguments)
{
    msgq_send_break = 0;
    return command_send_message_kind(user_id, arguments);
}

static int command_send_break_message(uint32_t user_id, const char *arguments)
{
    msgq_send_break = 1;
    int handled = command_send_message_kind(user_id, arguments);
    msgq_send_break = 0;
    if (!handled)
        console_failure(OPEN400I_MSG_INPUT, "Usage: SNDBRKMSG TOUSR(profile|*ALL) text\n");
    return handled;
}

static int command_send_message_kind(uint32_t user_id, const char *arguments)
{
    while (*arguments == ' ') ++arguments;
    static const char keyword[] = "TOUSR(";
    for (uint32_t i = 0; i + 1U < sizeof(keyword); ++i) {
        char c = arguments[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (c != keyword[i]) return 0;
    }
    const char *p = arguments + sizeof(keyword) - 1U;
    char target[10];
    uint32_t length = 0;
    while (*p != '\0' && *p != ')' && length + 1U < sizeof(target)) {
        char c = *p++;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        target[length++] = c;
    }
    target[length] = '\0';
    if (*p != ')' || length == 0) {
        console_failure(OPEN400I_MSG_INPUT, msgq_send_break
                        ? "Usage: SNDBRKMSG TOUSR(profile|*ALL) text\n"
                        : "Usage: SNDMSG TOUSR(profile|*ALL) text\n");
        return 1;
    }
    ++p;
    while (*p == ' ') ++p;
    if (*p == '\0') {
        console_failure(OPEN400I_MSG_INPUT, msgq_send_break
                        ? "Usage: SNDBRKMSG TOUSR(profile|*ALL) text\n"
                        : "Usage: SNDMSG TOUSR(profile|*ALL) text\n");
        return 1;
    }
    uint32_t text_length = 0;
    while (p[text_length] != '\0') ++text_length;
    if (command_equals(target, "*ALL")) {
        uint32_t sent = 0;
        for (uint32_t i = 0; i < profile_store_count(); ++i) {
            const struct open400i_user_profile *profile = profile_store_get(i);
            sent += (uint32_t)msgq_send_reporting(profile->user_id,
                                                  profile->name, user_id, p);
        }
        console_write_text(msgq_send_break ? "Break message sent to " : "Message sent to ");
        console_write_u32(sent);
        console_write_text(" profile(s).\n");
    } else {
        int index = profile_store_find(target);
        if (index < 0) {
            console_failure(OPEN400I_MSG_NOTFOUND, "Profile not found.\n");
            return 1;
        }
        const struct open400i_user_profile *profile = profile_store_get((uint32_t)index);
        if (msgq_send_reporting(profile->user_id, profile->name, user_id, p))
            console_write_text(msgq_send_break ? "Break message sent.\n" : "Message sent.\n");
    }
    if (text_length + 1U > MSGQ_TEXT_BYTES)
        console_write_text("(Message text was cut to 79 characters.)\n");
    return 1;
}

/* DSPMSG: show your messages, newest last, then mark them read. */
static void command_display_messages(uint32_t user_id)
{
    if (msgq_load(user_id) != 0) {
        console_write_text("Message queue data is invalid.\n");
        return;
    }
    if (message_count == 0) {
        console_write_text("No messages.\n");
        return;
    }
    console_write_text("Messages:\n");
    int changed = 0;
    for (uint32_t i = 0; i < message_count; ++i) {
        int unread = (messages[i].flags & MSGQ_FLAG_READ) == 0U;
        console_write_text(unread ? "  NEW  " : "       ");
        console_write_text((messages[i].flags & MSGQ_FLAG_BREAK) != 0U ? "Break from " : "From ");
        char sender[9];
        for (uint32_t n = 0; n < 8U; ++n) sender[n] = messages[i].sender_name[n];
        sender[8] = '\0';
        if (sender[0] != '\0') console_write_text(sender);
        else {
            console_write_text("*RETIRED:");
            console_write_u32(messages[i].sender_id);
        }
        console_write_text(": ");
        console_write_text(messages[i].text);
        console_write_text("\n");
        if (unread) {
            messages[i].flags |= MSGQ_FLAG_READ;
            changed = 1;
        }
    }
    if (changed && msgq_save(user_id) != 0)
        console_write_text("Could not mark messages as read.\n");
}

/* CLRMSGQ: delete every message in your queue. */
static void command_clear_messages(uint32_t user_id)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t name_length = msgq_name(user_id, name);
    int result = object_store_delete_as(0U, name, name_length);
    if (result == 0 || result == -2) console_write_text("Message queue cleared.\n");
    else console_write_text("Could not clear the message queue.\n");
}

/*
 * Command-script jobs (a first step toward plan M4's scripted batch mode).
 *
 * A script is an ordinary object whose value is console commands separated
 * by ';' or newlines, for example created with
 *     CRTOBJ DEMO/BUILD CRTLIB WORK; CRTOBJ WORK/A hello; DSPOBJ WORK/A
 * SBMJOB SCRIPT DEMO/BUILD queues it; RUNJOB runs it as the submitting profile.
 * Only non-interactive object commands and SNDMSG are allowed, so a script
 * never stops at a prompt. Each command is echoed with "> " and its output
 * is captured into the job log. CALL runs a catalog program as a step of the
 * same job (it gets no job ID of its own). The script stops at the first
 * command that is not allowed (exit status 1) or the first CALL whose program
 * fails or exits non-zero (status 3); 2 means the script could not be read
 * 4 means a variable, label, or IF error (see DCL/CHGVAR and
 * script_execute below), 5 means the 256-step limit was hit, and 0 means every
 * command ran. Commands
 * report their own errors (for example "Library not found") but do not stop
 * the script, much like a batch stream without error monitoring.
 *
 * A MONMSG step right after a CALL makes that CALL's failure non-fatal: the
 * job notes it and continues. Right after an object command (CRTLIB, CRTOBJ,
 * ADDLINE, DSPOBJ, DLTOBJ, DLTLIB, CHGOBJOWN, WRKOBJ, WRKLIB) that failed, it
 * marks the failure as monitored; such failures never stop the job anyway.
 * MONMSG EXEC(step) also runs that step when it monitored a failure. This
 * borrows the CL idea of a command-level message monitor in a much smaller
 * form: no message IDs, and a MONMSG after a step that worked does nothing.
 */
#define SCRIPT_MAX_BYTES 1024U
static uint8_t script_buffer[SCRIPT_MAX_BYTES + 1U];
static uint8_t script_objects[OPEN400I_OBJECT_LIST_MAX_BYTES];

#define SCRIPT_NOT_ALLOWED (-1)
#define SCRIPT_CALL_FAILED (-3)
#define SCRIPT_CLEANUP_FAILED (-4)
#define SCRIPT_COMMAND_FAILED (-6) /* an object command reported an error */
#define SCRIPT_ERROR (-5)          /* a script error stops the job (status 4) */
#define SCRIPT_ENDSEV_REACHED (-9) /* CHGJOB ENDSEV(): status 5 */

/*
 * Splits "name [PARM(p1 p2 ...)] [RTNVAL(&var)]" for CALL: copies the
 * program name and hands the parameters to the next program run.
 * Parameters are separated by blanks; one in quotes ('a b') may contain
 * blanks, and '' inside quotes is one quote. At most OPEN400I_PARAMETER_MAX
 * of up to 32 characters each. RTNVAL (scripts only) names the variable for
 * the program's result: result_var (16 bytes) gets "&NAME", or "" without
 * RTNVAL; pass 0 where RTNVAL is not allowed (the console).
 * Returns 1, or 0 after printing why.
 */
static int call_prepare(const char *arguments, char name[OPEN400I_PROGRAM_NAME_BYTES],
                        char *result_var)
{
    static const char usage[] =
        "Usage: CALL program [PARM(value ...)] [RTNVAL(&var)] (up to 4 values of 32 characters)\n";
    user_program_clear_parameters();
    if (result_var != 0) result_var[0] = '\0';
    while (*arguments == ' ') ++arguments;
    uint32_t length = 0;
    while (arguments[length] != '\0' && arguments[length] != ' ') {
        if (length + 1U >= OPEN400I_PROGRAM_NAME_BYTES) {
            console_failure(OPEN400I_MSG_NOTFOUND, "Program not in the catalog.\n");
            return 0;
        }
        name[length] = arguments[length];
        ++length;
    }
    name[length] = '\0';
    const char *p = arguments + length;
    int bad = 0;
    for (int part = 0; part < 2 && !bad; ++part) {
        while (*p == ' ') ++p;
        if (*p == '\0') break;
        const char *keyword = part == 0 ? "PARM(" : "RTNVAL(";
        uint32_t keyword_length = part == 0 ? 5U : 7U;
        int matches = 1;
        for (uint32_t i = 0; i < keyword_length; ++i) {
            char c = p[i];
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if (c != keyword[i]) matches = 0;
        }
        if (!matches) continue; /* PARM( absent: try RTNVAL( */
        p += keyword_length;
        if (part == 1) {
            uint32_t used = 0;
            while (*p != ')' && *p != '\0' && used < 15U) {
                if (result_var != 0) result_var[used] = *p;
                ++used;
                ++p;
            }
            if (result_var == 0 || *p != ')' || used < 2U || result_var[0] != '&')
                bad = 1;
            else
                result_var[used] = '\0';
            ++p;
            continue;
        }
        char value[OPEN400I_PARAMETER_MAX_BYTES];
        for (;;) {
            while (*p == ' ') ++p;
            if (*p == ')') break;
            if (*p == '\0') { bad = 1; break; }
            uint32_t used = 0;
            if (*p == '\'') {
                ++p;
                for (;;) {
                    if (*p == '\0') { bad = 1; break; }
                    if (*p == '\'') {
                        if (p[1] != '\'') { ++p; break; }
                        ++p;
                    }
                    if (used < sizeof(value)) value[used] = *p;
                    ++used;
                    ++p;
                }
                if (!bad && *p != ' ' && *p != ')') bad = 1;
            } else {
                while (*p != '\0' && *p != ' ' && *p != ')') {
                    if (used < sizeof(value)) value[used] = *p;
                    ++used;
                    ++p;
                }
            }
            if (bad || used > sizeof(value) || user_program_add_parameter(value, used) != 0) {
                bad = 1;
                break;
            }
        }
        if (!bad) ++p;
    }
    while (!bad && *p == ' ') ++p;
    if (bad || *p != '\0') {
        console_write_text(usage);
        user_program_clear_parameters();
        return 0;
    }
    return 1;
}

static int script_store_reference(const char *reference, const char *text,
                                  uint32_t text_length);

/*
 * CALL step: load and run one catalog program inside the script job. Its
 * output reaches the console, so the script's capture records it too.
 */
static uint32_t stream_program_file(const char *program, char file[STREAM_FILE_NAME_BYTES]);

static int script_call(uint32_t user_id, const char *arguments,
                       const struct open400i_program_entry *programs,
                       uint32_t program_count)
{
    char name[OPEN400I_PROGRAM_NAME_BYTES];
    char result_var[16];
    if (!call_prepare(arguments, name, result_var)) return SCRIPT_CALL_FAILED;
    uint32_t index = program_count;
    for (uint32_t i = 0; i < program_count; ++i)
        if (command_equals(name, programs[i].name)) index = i;
    uint64_t size = 0;
    uint8_t *image = (uint8_t *)OPEN400I_PROGRAM_STAGING;
    if (index == program_count) {
        /* A compiled program: the stream file NAME.PGM (2026-12-10). */
        char file[STREAM_FILE_NAME_BYTES];
        uint32_t file_length = stream_program_file(name, file);
        int read = file_length == 0 ? -2 :
            stream_file_read(user_id, file, file_length, 0, image, (uint32_t)OPEN400I_PROGRAM_MAX);
        int whole = file_length == 0 ? -2 : stream_file_size(user_id, file, file_length);
        if (read <= 0 || read != whole) {
            user_program_clear_parameters();
            console_failure(OPEN400I_MSG_NOTFOUND, "Program not in the catalog. No stream file NAME.PGM either.\n");
            return SCRIPT_CALL_FAILED;
        }
        size = (uint64_t)read;
    } else if (vscsi_load_program(index, image, OPEN400I_PROGRAM_MAX, &size) != 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Program load failed.\n");
        return SCRIPT_CALL_FAILED;
    }
    int run_status = user_program_run(image, size);
    if (!open400i_user_cleanup_ok) {
        console_write_text("Program cleanup failed; stopping the system.\n");
        return SCRIPT_CLEANUP_FAILED;
    }
    console_write_text("Program exit status: 0x");
    console_write_hex32((uint32_t)open400i_user_exit_status);
    console_write_text("\n");
    if (result_var[0] != '\0') {
        /*
         * RTNVAL: the program's SET_RESULT text, or empty if it set none.
         * Stored even when the program fails, so a MONMSG can look at it.
         */
        const char *text = 0;
        int result_length = user_program_result(&text);
        if (!script_store_reference(result_var, text,
                                    result_length < 0 ? 0U : (uint32_t)result_length))
            return SCRIPT_ERROR;
    }
    if (!open400i_user_exit_valid || open400i_user_exit_status != 0 ||
        run_status != 0) {
        console_failure(OPEN400I_MSG_CALL, "Called program failed.\n");
        return SCRIPT_CALL_FAILED;
    }
    return 0;
}

/* Runs one script line; returns 0 or one of the SCRIPT_* stop reasons. */
static void command_submit_script(uint32_t user_id, const char *arguments);
static uint32_t script_call_depth; /* 1 while a CALL SCRIPT runs */
/* CALL SCRIPT ... PARM(...): declared as &P1..&P4 when the body starts. */
static uint32_t script_preset_count;
static char script_preset_value[4][33];
static uint32_t script_preset_length[4];
static uint32_t script_preset_limit[4];
static uint8_t script_preset_decimal[4];
static uint8_t script_preset_scale[4];
static int script_call_script(uint32_t user_id, const char *arguments,
                              const struct open400i_program_entry *programs,
                              uint32_t program_count);
static int command_submit_program(uint32_t user_id, const char *program_name,
                                  uint32_t limit);
static int submit_split_limit(uint32_t user_id, const char *arguments,
                              char *name, uint32_t capacity, uint32_t *limit);

static void command_record_file(uint32_t user_id, const char *arguments, int which);

/* Record-file command names, in command_record_file()'s order. */
static int record_file_command(const char *command, const char **arguments)
{
    if ((*arguments = command_argument(command, "CRTPF")) != 0) return 0;
    if ((*arguments = command_argument(command, "ADDRCD")) != 0) return 1;
    if ((*arguments = command_argument(command, "CHGRCD")) != 0) return 2;
    if ((*arguments = command_argument(command, "DLTRCD")) != 0) return 3;
    if ((*arguments = command_argument(command, "DSPPFM")) != 0) return 4;
    if ((*arguments = command_argument(command, "CLRPFM")) != 0) return 5;
    if ((*arguments = command_argument(command, "CRTDTAQ")) != 0) return 6;
    if ((*arguments = command_argument(command, "SNDDTAQ")) != 0) return 7;
    if ((*arguments = command_argument(command, "DSPDTAQ")) != 0) return 8;
    if ((*arguments = command_argument(command, "CLRDTAQ")) != 0) return 9;
    if ((*arguments = command_argument(command, "DSPFFD")) != 0) return 10;
    if ((*arguments = command_argument(command, "CRTAUTL")) != 0) return 11;
    if ((*arguments = command_argument(command, "DLTAUTL")) != 0) return 12;
    if ((*arguments = command_argument(command, "ADDAUTLE")) != 0) return 13;
    if ((*arguments = command_argument(command, "RMVAUTLE")) != 0) return 14;
    if ((*arguments = command_argument(command, "DSPAUTL")) != 0) return 15;
    if ((*arguments = command_argument(command, "SAVLIB")) != 0) return 16;
    if ((*arguments = command_argument(command, "RSTLIB")) != 0) return 17;
    if ((*arguments = command_argument(command, "DSPSAVF")) != 0) return 18;
    if ((*arguments = command_argument(command, "SQL")) != 0) return 19;
    if ((*arguments = command_argument(command, "CRTLF")) != 0) return 20;
    if ((*arguments = command_argument(command, "DSPDBR")) != 0) return 21;
    if ((*arguments = command_argument(command, "CRTMSGF")) != 0) return 22;
    if ((*arguments = command_argument(command, "ADDMSGD")) != 0) return 23;
    if ((*arguments = command_argument(command, "RMVMSGD")) != 0) return 24;
    /* DSPMSGD alone lists the system's failure IDs (the command loop). */
    if ((*arguments = command_argument(command, "DSPMSGD")) != 0 && **arguments != '\0')
        return 25;
    return -1;
}

#define SCRIPT_NOT_COMPILE (-100)
static int script_compile(uint32_t user_id, const char *command,
                          const struct open400i_program_entry *programs,
                          uint32_t program_count);

static int script_dispatch(uint32_t user_id, const char *command,
                           const struct open400i_program_entry *programs,
                           uint32_t program_count)
{
    const char *arguments;
    int compiled = script_compile(user_id, command, programs, program_count);
    if (compiled != SCRIPT_NOT_COMPILE) return compiled;
    int file_command = record_file_command(command, &arguments);
    if (file_command >= 0) {
        command_completed = 0;
        command_record_file(user_id, arguments, file_command);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    /*
     * SBMJOB from a script queues a follow-up job for the same profile; it
     * runs at a later RUNJOB (RUNJOB *ALL counts only jobs ready when it
     * started), never inside this one.
     */
    if ((arguments = command_argument(command, "SBMJOB SCRIPT")) != 0) {
        command_completed = 0;
        command_submit_script(user_id, arguments);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "SBMJOB")) != 0 && *arguments != '\0') {
        char name[32];
        uint32_t limit = 0;
        if (!submit_split_limit(user_id, arguments, name, sizeof(name), &limit))
            return SCRIPT_COMMAND_FAILED;
        for (uint32_t i = 0; i < program_count; ++i)
            if (command_equals(name, programs[i].name))
                return command_submit_program(user_id, programs[i].name, limit) == 0
                    ? 0 : SCRIPT_COMMAND_FAILED;
        console_failure(OPEN400I_MSG_NOTFOUND, "Program not in the catalog.\n");
        return SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "CALL SCRIPT")) != 0)
        return script_call_script(user_id, arguments, programs, program_count);
    if ((arguments = command_argument(command, "CALL")) != 0 && *arguments != '\0')
        return script_call(user_id, arguments, programs, program_count);
    if ((arguments = command_argument(command, "SNDMSG")) != 0) {
        if (!command_send_message(user_id, arguments)) {
            console_write_text(arguments);
            console_write_text("\n");
        }
        return 0;
    }
    if ((arguments = command_argument(command, "SNDBRKMSG")) != 0)
        return command_send_break_message(user_id, arguments) ? 0 : SCRIPT_COMMAND_FAILED;
    command_completed = 0;
    if ((arguments = command_argument(command, "CRTLIB")) != 0) {
        command_create_library(user_id, arguments);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "CRTOBJ")) != 0) {
        command_create_object(user_id, arguments);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "DSPOBJ")) != 0) {
        command_display_object(user_id, arguments);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "ADDLINE")) != 0) {
        command_add_line(user_id, arguments);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "DLTOBJ")) != 0) {
        command_delete_object(user_id, arguments);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "DLTLIB")) != 0) {
        command_delete_library(user_id, arguments, script_objects,
                               sizeof(script_objects));
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "CHGOBJOWN")) != 0) {
        command_change_object_owner(user_id, arguments);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "GRTOBJAUT")) != 0) {
        command_object_authority(user_id, arguments, 1);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "RVKOBJAUT")) != 0) {
        command_object_authority(user_id, arguments, 0);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "DSPOBJAUT")) != 0) {
        command_display_object_authority(user_id, arguments);
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if ((arguments = command_argument(command, "WRKOBJ")) != 0) {
        command_work_objects(user_id, arguments, script_objects,
                             sizeof(script_objects));
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    if (command_equals(command, "WRKLIB")) {
        command_work_libraries(user_id, script_objects, sizeof(script_objects));
        return command_completed ? 0 : SCRIPT_COMMAND_FAILED;
    }
    return SCRIPT_NOT_ALLOWED;
}

/*
 * Copies the next non-empty script step (split at ';' or line ends, trimmed)
 * into line and advances *position. Returns its length, or 0 at the end.
 */
static uint32_t script_next_step(uint32_t length, uint32_t *position,
                                 char line[96])
{
    for (;;) {
        uint32_t line_length = 0;
        while (*position < length && (script_buffer[*position] == ' ' ||
               script_buffer[*position] == ';' || script_buffer[*position] == '\n' ||
               script_buffer[*position] == '\r')) ++*position;
        if (*position >= length) {
            line[0] = '\0';
            return 0;
        }
        while (*position < length && script_buffer[*position] != ';' &&
               script_buffer[*position] != '\n' && script_buffer[*position] != '\r') {
            if (line_length + 1U < 96U)
                line[line_length++] = (char)script_buffer[*position];
            ++*position;
        }
        while (line_length != 0 && line[line_length - 1U] == ' ') --line_length;
        line[line_length] = '\0';
        if (line_length != 0) return line_length;
    }
}

/*
 * Script variables: a small, CL-flavoured subset.
 *   DCL VAR(&NAME) [TYPE(*CHAR)] [LEN(n)] [VALUE(text)]
 *   CHGVAR VAR(&NAME) VALUE(text)
 * &NAME (1-10 characters, A-Z first, then A-Z 0-9 _) in any later step is
 * replaced by the variable's value before the step runs. Values are text of
 * up to 32 characters; VALUE('quoted text') keeps spaces and parentheses
 * literally. There are no numeric or logical types, expressions, or
 * conditions; an undeclared or malformed variable stops the job with exit
 * status 4. Variables live only for the job that declares them.
 */
#define SCRIPT_VAR_MAX 16U
#define SCRIPT_VAR_NAME_BYTES 11U
#define SCRIPT_VAR_VALUE_BYTES 33U
static char script_var_names[SCRIPT_VAR_MAX][SCRIPT_VAR_NAME_BYTES];
static char script_var_values[SCRIPT_VAR_MAX][SCRIPT_VAR_VALUE_BYTES];
static uint32_t script_var_lengths[SCRIPT_VAR_MAX];
static uint32_t script_var_limits[SCRIPT_VAR_MAX];   /* LEN: characters or digits */
static uint8_t script_var_decimal[SCRIPT_VAR_MAX];   /* 1 *DEC, 2 *LGL, 0 *CHAR */
/* Decimal places of a *DEC declared LEN(digits places) (2026-12-06). */
static uint8_t script_var_scale[SCRIPT_VAR_MAX];

/*
 * Parses an optionally signed decimal integer of 1-9 digits (the whole text).
 * Returns 1 and the value, or 0 if text is not such a number.
 */
static int script_parse_integer(const char *text, int32_t *value)
{
    int negative = 0;
    if (*text == '-' || *text == '+') negative = *text++ == '-';
    uint32_t digits = 0;
    int32_t result = 0;
    for (; *text >= '0' && *text <= '9'; ++text) {
        if (++digits > 9U) return 0;
        result = result * 10 + (*text - '0');
    }
    if (digits == 0 || *text != '\0') return 0;
    *value = negative ? -result : result;
    return 1;
}

/* Writes value in decimal (with '-' when negative) into out; returns length. */
static uint32_t script_format_integer(int32_t value, char *out)
{
    uint32_t length = 0;
    uint32_t magnitude = value < 0 ? (uint32_t)(-(int64_t)value) : (uint32_t)value;
    if (value < 0) out[length++] = '-';
    char digits[10];
    uint32_t count = 0;
    do {
        digits[count++] = (char)('0' + magnitude % 10U);
        magnitude /= 10U;
    } while (magnitude != 0);
    while (count != 0) out[length++] = digits[--count];
    out[length] = '\0';
    return length;
}

/*
 * A *DEC value: "a", or "a op b" with op one of + - * / and integer
 * operands (after substitution). Division truncates toward zero. A result
 * too big for 9 digits comes back as 1,000,000,000 so the caller's LEN
 * check rejects it. Returns 1 and the result, 0 if malformed, or -1 after
 * printing "Division by zero.".
 */
static int script_decimal_expression(const char *text, int32_t *result)
{
    char left[16], op[4], right[16];
    uint32_t n = 0;
    while (*text == ' ') ++text;
    while (*text != ' ' && *text != '\0') {
        if (n + 1U >= sizeof(left)) return 0;
        left[n++] = *text++;
    }
    left[n] = '\0';
    int32_t a = 0, b = 0;
    if (!script_parse_integer(left, &a)) return 0;
    while (*text == ' ') ++text;
    if (*text == '\0') {
        *result = a;
        return 1;
    }
    n = 0;
    while (*text != ' ' && *text != '\0') {
        if (n + 1U >= sizeof(op)) return 0;
        op[n++] = *text++;
    }
    op[n] = '\0';
    while (*text == ' ') ++text;
    n = 0;
    while (*text != ' ' && *text != '\0') {
        if (n + 1U >= sizeof(right)) return 0;
        right[n++] = *text++;
    }
    right[n] = '\0';
    while (*text == ' ') ++text;
    if (*text != '\0' || !script_parse_integer(right, &b)) return 0;
    if (op[1] != '\0') return 0;
    int64_t wide;
    if (op[0] == '+') wide = (int64_t)a + b;
    else if (op[0] == '-') wide = (int64_t)a - b;
    else if (op[0] == '*') wide = (int64_t)a * b;
    else if (op[0] == '/') {
        if (b == 0) {
            console_write_text("Division by zero.\n");
            return -1;
        }
        wide = (int64_t)(a / b);
    } else {
        return 0;
    }
    if (wide >= 1000000000 || wide <= -1000000000) wide = 1000000000;
    *result = (int32_t)wide;
    return 1;
}

/*
 * A *DEC value with decimal places (2026-12-06): "a" or "a op b" (op one of
 * + - * /), operands with or without a decimal point, computed exactly and
 * cut (not rounded) to `scale` places. Writes the text to out. Returns 1,
 * 0 if malformed, or -1 after printing why (division by zero, too many
 * digits for LEN).
 */
static int script_fixed_expression(const char *text, uint32_t digits, uint32_t scale,
                                   char *out, uint32_t *out_length)
{
    char left[40], op[4], right[40];
    uint32_t n = 0;
    while (*text == ' ') ++text;
    while (*text != ' ' && *text != '\0') {
        if (n + 1U >= sizeof(left)) return 0;
        left[n++] = *text++;
    }
    left[n] = '\0';
    struct open400i_decimal a, b, result;
    if (!open400i_decimal_parse(left, &a)) return 0;
    while (*text == ' ') ++text;
    if (*text == '\0') {
        result.magnitude = a.magnitude; /* no struct copies in the kernel */
        result.scale = a.scale;
        result.negative = a.negative;
    } else {
        n = 0;
        while (*text != ' ' && *text != '\0') {
            if (n + 1U >= sizeof(op)) return 0;
            op[n++] = *text++;
        }
        op[n] = '\0';
        while (*text == ' ') ++text;
        n = 0;
        while (*text != ' ' && *text != '\0') {
            if (n + 1U >= sizeof(right)) return 0;
            right[n++] = *text++;
        }
        right[n] = '\0';
        while (*text == ' ') ++text;
        if (*text != '\0' || op[1] != '\0' || !open400i_decimal_parse(right, &b)) return 0;
        int done = open400i_decimal_operate(&a, op[0], &b, scale, &result);
        if (done < 0) {
            console_write_text("Division by zero.\n");
            return -1;
        }
        if (done == 0 && op[0] != '+' && op[0] != '-' && op[0] != '*' && op[0] != '/')
            return 0;
        if (done == 0) {
            console_write_text("Result has more digits than LEN.\n");
            return -1;
        }
    }
    if (!open400i_decimal_fit(&result, digits, scale)) {
        console_write_text("Result has more digits than LEN.\n");
        return -1;
    }
    *out_length = open400i_decimal_format(&result, out);
    return 1;
}

static int script_has_point(const char *text)
{
    for (; *text != '\0'; ++text)
        if (*text == '.') return 1;
    return 0;
}
static uint32_t script_var_count;

static int script_var_name_byte(char c, int first)
{
    if (c >= 'A' && c <= 'Z') return 1;
    if (first) return 0;
    return (c >= '0' && c <= '9') || c == '_';
}

static char script_upper(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

/* Index of the variable spelled text[0..length), or -1. */
static int script_var_find(const char *text, uint32_t length)
{
    for (uint32_t i = 0; i < script_var_count; ++i) {
        uint32_t n = 0;
        while (n < length && script_var_names[i][n] != '\0' &&
               script_var_names[i][n] == script_upper(text[n])) ++n;
        if (n == length && script_var_names[i][n] == '\0') return (int)i;
    }
    return -1;
}

/*
 * Finds KEYWORD( ... ) in arguments (case-insensitive, at a word start) and
 * copies the inside to out. A value starting with ' runs to the closing '
 * (doubled '' is one quote) and must then be followed by ). Returns the
 * length, -1 if the keyword is absent, or -2 if it is malformed or too long.
 */
/* Set when the last keyword value was wholly quoted, as in VALUE('a b'). */
static int script_value_was_quoted;

static int script_keyword_value(const char *arguments, const char *keyword,
                                char *out, uint32_t capacity)
{
    script_value_was_quoted = 0;
    uint32_t keyword_length = 0;
    while (keyword[keyword_length] != '\0') ++keyword_length;
    for (uint32_t start = 0; arguments[start] != '\0'; ++start) {
        if (start != 0 && arguments[start - 1U] != ' ') continue;
        uint32_t k = 0;
        while (k < keyword_length &&
               script_upper(arguments[start + k]) == keyword[k]) ++k;
        if (k != keyword_length || arguments[start + k] != '(') continue;
        const char *open = arguments + start + k + 1U;
        const char *cursor = open;
        uint32_t length = 0;
        if (*cursor == '\'') {
            /* A wholly quoted value: VALUE('a (b)'). */
            ++cursor;
            int closed = 0;
            for (;;) {
                if (*cursor == '\0') return -2;
                if (*cursor == '\'') {
                    if (cursor[1] != '\'') { closed = 1; break; }
                    ++cursor;
                }
                if (length + 1U >= capacity) return -2;
                out[length++] = *cursor++;
            }
            if (closed && cursor[1] == ')') {
                out[length] = '\0';
                script_value_was_quoted = 1;
                return (int)length;
            }
            /* Quotes inside a longer value, as in COND('a b' *EQ x). */
            cursor = open;
            length = 0;
        }
        /* Raw text up to the matching ')', keeping quotes and nesting. */
        uint32_t depth = 0;
        int quoted = 0;
        while (*cursor != ')' || depth != 0 || quoted) {
            if (*cursor == '\0' || length + 1U >= capacity) return -2;
            if (*cursor == '\'') quoted = !quoted;
            else if (!quoted && *cursor == '(') ++depth;
            else if (!quoted && *cursor == ')') --depth;
            out[length++] = *cursor++;
        }
        out[length] = '\0';
        return (int)length;
    }
    return -1;
}

/*
 * Replaces every &NAME in text with its value, writing to out (96 bytes).
 * Returns 0, or prints why and returns -1 (undeclared, or result too long).
 */
/* Is text at "%SST(" (any case)? */
static int script_is_substring(const char *text)
{
    return text[0] == '%' && script_upper(text[1]) == 'S' &&
           script_upper(text[2]) == 'S' && script_upper(text[3]) == 'T' &&
           text[4] == '(';
}

/*
 * %SST(&name start length): characters start..start+length-1 (from 1) of a
 * variable. Returns the number of characters consumed from text and sets
 * *index, *from and *count, or returns 0 after printing why.
 */
static uint32_t script_parse_substring(const char *text, int *index,
                                       uint32_t *from, uint32_t *count)
{
    uint32_t i = 5;
    while (text[i] == ' ') ++i;
    if (text[i] != '&') goto malformed;
    ++i;
    uint32_t name_start = i;
    while (script_var_name_byte(script_upper(text[i]), i == name_start)) ++i;
    uint32_t name_length = i - name_start;
    *index = name_length != 0 && name_length < SCRIPT_VAR_NAME_BYTES
        ? script_var_find(text + name_start, name_length) : -1;
    if (*index < 0) {
        console_write_text("Variable not declared: &");
        console_write_bytes(text + name_start, name_length);
        console_write_text("\n");
        return 0;
    }
    uint32_t numbers[2] = {0, 0};
    for (uint32_t n = 0; n < 2U; ++n) {
        while (text[i] == ' ') ++i;
        uint32_t digits = 0;
        while (text[i] >= '0' && text[i] <= '9' && digits < 3U) {
            numbers[n] = numbers[n] * 10U + (uint32_t)(text[i] - '0');
            ++digits;
            ++i;
        }
        if (digits == 0) goto malformed;
    }
    while (text[i] == ' ') ++i;
    if (text[i] != ')') goto malformed;
    if (numbers[0] == 0 || numbers[1] == 0 ||
        numbers[0] + numbers[1] - 1U > script_var_lengths[*index]) {
        console_write_text("%SST is outside the variable's value.\n");
        return 0;
    }
    *from = numbers[0] - 1U;
    *count = numbers[1];
    return i + 1U;
malformed:
    console_failure(OPEN400I_MSG_INPUT, "Usage: %SST(&name start length)\n");
    return 0;
}

/*
 * %LEN(&name) or %TRIM(&name) at text (any case)? Returns 1 or 2 and sets
 * *prefix to the length of "%LEN(" or "%TRIM(", else returns 0.
 */
static int script_is_len_or_trim(const char *text, uint32_t *prefix)
{
    if (text[0] != '%') return 0;
    if (script_upper(text[1]) == 'L' && script_upper(text[2]) == 'E' &&
        script_upper(text[3]) == 'N' && text[4] == '(') {
        *prefix = 5;
        return 1;
    }
    if (script_upper(text[1]) == 'T' && script_upper(text[2]) == 'R' &&
        script_upper(text[3]) == 'I' && script_upper(text[4]) == 'M' &&
        text[5] == '(') {
        *prefix = 6;
        return 2;
    }
    return 0;
}

/* Is text at "%SCAN(" (any case)? */
static int script_is_scan(const char *text)
{
    return text[0] == '%' && script_upper(text[1]) == 'S' &&
           script_upper(text[2]) == 'C' && script_upper(text[3]) == 'A' &&
           script_upper(text[4]) == 'N' && text[5] == '(';
}

/*
 * %DAYS(, %ADDDAYS(, %SECS( or %ADDSECS( at text (any case)? Returns 1, 2,
 * 3 or 4 and sets *prefix to the length of the name and its parenthesis,
 * else 0 (2026-12-06).
 */
static int script_is_date_function(const char *text, uint32_t *prefix)
{
    static const char days[] = "%DAYS(";
    static const char add[] = "%ADDDAYS(";
    static const char secs[] = "%SECS(";
    static const char add_secs[] = "%ADDSECS(";
    uint32_t n = 0;
    while (n < 6U && script_upper(text[n]) == secs[n]) ++n;
    if (n == 6U) { *prefix = 6U; return 3; }
    n = 0;
    while (n < 9U && script_upper(text[n]) == add_secs[n]) ++n;
    if (n == 9U) { *prefix = 9U; return 4; }
    n = 0;
    while (n < 6U && script_upper(text[n]) == days[n]) ++n;
    if (n == 6U) { *prefix = 6U; return 1; }
    n = 0;
    while (n < 9U && script_upper(text[n]) == add[n]) ++n;
    if (n == 9U) { *prefix = 9U; return 2; }
    return 0;
}

/* Any built-in function call (%SST, %LEN, %TRIM, %SCAN, %DAYS, %ADDDAYS,
 * %SECS, %ADDSECS)? */
static int script_is_function(const char *text)
{
    uint32_t prefix = 0;
    return script_is_substring(text) || script_is_scan(text) ||
           script_is_len_or_trim(text, &prefix) != 0 ||
           script_is_date_function(text, &prefix) != 0;
}

/*
 * Reads &name at text[*i] (advancing *i); returns the variable's index, or
 * -1 after printing "Variable not declared" (or -2 if there is no name).
 */
static int script_function_variable_at(const char *text, uint32_t *i)
{
    if (text[*i] != '&') return -2;
    ++*i;
    uint32_t name_start = *i;
    while (script_var_name_byte(script_upper(text[*i]), *i == name_start)) ++*i;
    uint32_t name_length = *i - name_start;
    if (name_length == 0) return -2;
    int index = name_length < SCRIPT_VAR_NAME_BYTES
        ? script_var_find(text + name_start, name_length) : -1;
    if (index < 0) {
        console_write_text("Variable not declared: &");
        console_write_bytes(text + name_start, name_length);
        console_write_text("\n");
    }
    return index;
}

/*
 * %SCAN('text' &source) or %SCAN(&pattern &source): the position (from 1)
 * of the first occurrence of the pattern in the source's value, or 0.
 * Returns the characters consumed, or 0 after printing why.
 */
static uint32_t script_parse_scan(const char *text, int32_t *position)
{
    char pattern[SCRIPT_VAR_VALUE_BYTES];
    uint32_t pattern_length = 0;
    uint32_t i = 6;
    while (text[i] == ' ') ++i;
    if (text[i] == '\'') {
        ++i;
        while (text[i] != '\'' && text[i] != '\0') {
            if (pattern_length + 1U >= sizeof(pattern)) goto malformed;
            pattern[pattern_length++] = text[i++];
        }
        if (text[i] != '\'') goto malformed;
        ++i;
    } else {
        int index = script_function_variable_at(text, &i);
        if (index == -2) goto malformed;
        if (index < 0) return 0;
        for (; pattern_length < script_var_lengths[index]; ++pattern_length)
            pattern[pattern_length] = script_var_values[index][pattern_length];
    }
    if (text[i] != ' ') goto malformed;
    while (text[i] == ' ') ++i;
    int source = script_function_variable_at(text, &i);
    if (source == -2) goto malformed;
    if (source < 0) return 0;
    while (text[i] == ' ') ++i;
    if (text[i] != ')' || pattern_length == 0) goto malformed;
    *position = 0;
    uint32_t source_length = script_var_lengths[source];
    for (uint32_t at = 0; at + pattern_length <= source_length; ++at) {
        uint32_t n = 0;
        while (n < pattern_length &&
               script_var_values[source][at + n] == pattern[n]) ++n;
        if (n == pattern_length) {
            *position = (int32_t)at + 1;
            break;
        }
    }
    return i + 1U;
malformed:
    console_failure(OPEN400I_MSG_INPUT, "Usage: %SCAN('text' &name) or %SCAN(&pattern &name)\n");
    return 0;
}

/*
 * The variable inside %LEN(&name) / %TRIM(&name): sets *index and returns
 * the characters consumed (through the closing parenthesis), or 0 after
 * printing why.
 */
static uint32_t script_parse_function_variable(const char *text, uint32_t prefix,
                                               int *index)
{
    uint32_t i = prefix;
    while (text[i] == ' ') ++i;
    if (text[i] != '&') goto malformed;
    ++i;
    uint32_t name_start = i;
    while (script_var_name_byte(script_upper(text[i]), i == name_start)) ++i;
    uint32_t name_length = i - name_start;
    while (text[i] == ' ') ++i;
    if (name_length == 0 || text[i] != ')') goto malformed;
    *index = name_length < SCRIPT_VAR_NAME_BYTES
        ? script_var_find(text + name_start, name_length) : -1;
    if (*index < 0) {
        console_write_text("Variable not declared: &");
        console_write_bytes(text + name_start, name_length);
        console_write_text("\n");
        return 0;
    }
    return i + 1U;
malformed:
    console_failure(OPEN400I_MSG_INPUT, "Usage: %LEN(&name) or %TRIM(&name)\n");
    return 0;
}

/*
 * One argument of a date function at text[*i]: a variable's value or a
 * word (up to a blank or ')'). Copies at most 19 characters; returns the
 * length, or -1 (reason printed) for an undeclared variable or nothing.
 */
static int script_date_argument(const char *text, uint32_t *i, char out[20])
{
    while (text[*i] == ' ') ++*i;
    uint32_t length = 0;
    if (text[*i] == '&') {
        int index = script_function_variable_at(text, i);
        if (index < 0) return index == -2 ? -2 : -1;
        uint32_t from = 0, to = script_var_lengths[index];
        while (from < to && script_var_values[index][from] == ' ') ++from;
        while (to > from && script_var_values[index][to - 1U] == ' ') --to;
        if (to - from > 19U) return -2;
        for (uint32_t n = from; n < to; ++n) out[length++] = script_var_values[index][n];
    } else {
        while (text[*i] != ' ' && text[*i] != ')' && text[*i] != '\0') {
            if (length == 19U) return -2;
            out[length++] = text[(*i)++];
        }
    }
    out[length] = '\0';
    return length == 0 ? -2 : (int)length;
}

/*
 * %DAYS(a b): the days from date a to date b (negative if b is earlier).
 * %ADDDAYS(d n): the date n days after d (n may be negative). Dates are
 * YYYY-MM-DD; each argument is a variable or a literal. Writes the result
 * to out (digits or a date) and returns the characters consumed, or 0
 * after printing why (2026-12-06).
 * %SECS(a b): the seconds from timestamp a to timestamp b; %ADDSECS(t n):
 * the timestamp n seconds after t. Timestamps are YYYY-MM-DD-HH.MM.SS
 * (2026-12-06); results must fit in -2147483648..2147483647 seconds.
 */
static uint32_t script_parse_date_function(const char *text, int which, uint32_t prefix,
                                           char out[20], uint32_t *out_length)
{
    char first[20], second[20];
    uint32_t i = prefix;
    int a = script_date_argument(text, &i, first);
    if (a == -1) return 0;
    if (a < 0 || text[i] != ' ') goto malformed;
    int b = script_date_argument(text, &i, second);
    if (b == -1) return 0;
    while (text[i] == ' ') ++i;
    if (b < 0 || text[i] != ')') goto malformed;
    if (which >= 3) {
        int64_t start = 0, end = 0;
        if (a != 19 || !open400i_timestamp_parse(first, &start)) {
            console_failure(OPEN400I_MSG_INPUT, "Not a timestamp (YYYY-MM-DD-HH.MM.SS): ");
            console_write_text(first);
            console_write_text("\n");
            return 0;
        }
        if (which == 3) {
            if (b != 19 || !open400i_timestamp_parse(second, &end)) {
                console_failure(OPEN400I_MSG_INPUT, "Not a timestamp (YYYY-MM-DD-HH.MM.SS): ");
                console_write_text(second);
                console_write_text("\n");
                return 0;
            }
            int64_t difference = end - start;
            if (difference > 2147483647LL || difference < -2147483647LL - 1LL) {
                console_failure(OPEN400I_MSG_INPUT, "%SECS: the timestamps are more than 68 years apart.\n");
                return 0;
            }
            *out_length = script_format_integer((int32_t)difference, out);
        } else {
            int32_t count = 0;
            if (!script_parse_integer(second, &count) ||
                !open400i_timestamp_format(start + count, out)) {
                console_failure(OPEN400I_MSG_INPUT,
                                "%ADDSECS needs a whole number of seconds within 0001-01-01..9999-12-31.\n");
                return 0;
            }
            *out_length = 19U;
        }
        return i + 1U;
    }
    int32_t from = 0;
    if (a != 10 || !open400i_date_parse(first, &from)) {
        console_failure(OPEN400I_MSG_INPUT, "Not a date (YYYY-MM-DD): ");
        console_write_text(first);
        console_write_text("\n");
        return 0;
    }
    if (which == 1) {
        int32_t to = 0;
        if (b != 10 || !open400i_date_parse(second, &to)) {
            console_failure(OPEN400I_MSG_INPUT, "Not a date (YYYY-MM-DD): ");
            console_write_text(second);
            console_write_text("\n");
            return 0;
        }
        *out_length = script_format_integer(to - from, out);
    } else {
        int32_t count = 0;
        if (!script_parse_integer(second, &count) || count > 3652058 || count < -3652058 ||
            !open400i_date_format(from + count, out)) {
            console_failure(OPEN400I_MSG_INPUT,
                            "%ADDDAYS needs a whole number of days within 0001-01-01..9999-12-31.\n");
            return 0;
        }
        *out_length = 10U;
    }
    return i + 1U;
malformed:
    console_failure(OPEN400I_MSG_INPUT, "Usage: %DAYS(date date), %ADDDAYS(date days), %SECS(ts ts) or %ADDSECS(ts secs)\n");
    return 0;
}

static int script_substitute(const char *text, char out[96])
{
    uint32_t length = 0;
    for (uint32_t i = 0; text[i] != '\0';) {
        uint32_t date_prefix = 0;
        int date_function = script_is_date_function(text + i, &date_prefix);
        if (date_function != 0) {
            char result[20];
            uint32_t result_length = 0;
            uint32_t used = script_parse_date_function(text + i, date_function, date_prefix,
                                                       result, &result_length);
            if (used == 0) return -1;
            for (uint32_t n = 0; n < result_length; ++n) {
                if (length + 1U >= 96U) goto too_long;
                out[length++] = result[n];
            }
            i += used;
            continue;
        }
        if (script_is_scan(text + i)) {
            int32_t found = 0;
            uint32_t used = script_parse_scan(text + i, &found);
            if (used == 0) return -1;
            char digits[12];
            uint32_t digit_count = script_format_integer(found, digits);
            for (uint32_t n = 0; n < digit_count; ++n) {
                if (length + 1U >= 96U) goto too_long;
                out[length++] = digits[n];
            }
            i += used;
            continue;
        }
        uint32_t prefix = 0;
        int function = script_is_len_or_trim(text + i, &prefix);
        if (function != 0) {
            int index = -1;
            uint32_t used = script_parse_function_variable(text + i, prefix, &index);
            if (used == 0) return -1;
            const char *value = script_var_values[index];
            uint32_t from = 0, to = script_var_lengths[index];
            char digits[12];
            if (function == 1) {
                /* %LEN: characters in the current value, as digits. */
                to = script_format_integer((int32_t)to, digits);
                value = digits;
            } else {
                /* %TRIM: without leading and trailing blanks. */
                while (from < to && value[from] == ' ') ++from;
                while (to > from && value[to - 1U] == ' ') --to;
            }
            for (uint32_t n = from; n < to; ++n) {
                if (length + 1U >= 96U) goto too_long;
                out[length++] = value[n];
            }
            i += used;
            continue;
        }
        if (script_is_substring(text + i)) {
            int index = -1;
            uint32_t from = 0, count = 0;
            uint32_t used = script_parse_substring(text + i, &index, &from, &count);
            if (used == 0) return -1;
            for (uint32_t n = 0; n < count; ++n) {
                if (length + 1U >= 96U) goto too_long;
                out[length++] = script_var_values[index][from + n];
            }
            i += used;
            continue;
        }
        if (text[i] == '&' && i >= 8U && text[i - 8U] == ' ') {
            /* RTNVAL(&name) names the variable that receives a result: kept. */
            static const char keep[] = "RTNVAL(";
            uint32_t k = 0;
            while (k < 7U && script_upper(text[i - 7U + k]) == keep[k]) ++k;
            if (k == 7U) {
                while (text[i] != ')' && text[i] != '\0') {
                    if (length + 1U >= 96U) goto too_long;
                    out[length++] = text[i++];
                }
                continue;
            }
        }
        if (text[i] == '&' && script_var_name_byte(script_upper(text[i + 1U]), 1)) {
            uint32_t name_length = 0;
            while (script_var_name_byte(script_upper(text[i + 1U + name_length]),
                                        name_length == 0)) ++name_length;
            int index = name_length < SCRIPT_VAR_NAME_BYTES
                ? script_var_find(text + i + 1U, name_length) : -1;
            if (index < 0) {
                console_write_text("Variable not declared: ");
                console_write_bytes(text + i, name_length + 1U);
                console_write_text("\n");
                return -1;
            }
            for (uint32_t n = 0; n < script_var_lengths[index]; ++n) {
                if (length + 1U >= 96U) goto too_long;
                out[length++] = script_var_values[index][n];
            }
            i += 1U + name_length;
            continue;
        }
        if (length + 1U >= 96U) goto too_long;
        out[length++] = text[i++];
    }
    out[length] = '\0';
    return 0;
too_long:
    console_failure(OPEN400I_MSG_TOOLONG, "Step is longer than 95 characters after substitution.\n");
    return -1;
}

/*
 * Recognises a *CAT, *BCAT or *TCAT word at text (case-insensitive, followed
 * by a blank or the end). Returns 1, 2 or 3 and its length, or 0.
 */
static int script_cat_operator(const char *text, uint32_t *length)
{
    uint32_t n = 0;
    char word[8];
    while (n < 6U && text[n] != ' ' && text[n] != '\0') {
        word[n] = script_upper(text[n]);
        ++n;
    }
    if (text[n] != ' ' && text[n] != '\0') return 0;
    word[n] = '\0';
    *length = n;
    if (command_equals(word, "*CAT")) return 1;
    if (command_equals(word, "*BCAT")) return 2;
    if (command_equals(word, "*TCAT")) return 3;
    return 0;
}

/*
 * A *CHAR value joined with *CAT (as is), *BCAT (left side's trailing blanks
 * trimmed, then one blank) or *TCAT (left side's trailing blanks trimmed).
 * Operands are 'quoted text' (taken literally) or words (variables
 * substituted). Returns 1 with the result in out (96 bytes), 0 if raw has
 * no operator (use plain substitution), or -1 after printing an error.
 */
static int script_concatenate(const char *raw, char out[96])
{
    /* First pass: is there an operator outside quotes? */
    int quoted = 0, found = 0;
    for (uint32_t i = 0; raw[i] != '\0'; ++i) {
        uint32_t op_length = 0;
        if (raw[i] == '\'') quoted = !quoted;
        else if (!quoted && raw[i] == '*' && (i == 0 || raw[i - 1U] == ' ') &&
                 script_cat_operator(raw + i, &op_length) != 0) found = 1;
    }
    if (!found) return 0;
    uint32_t length = 0;
    int pending_operator = 0;
    int seen_operand = 0;
    const char *cursor = raw;
    for (;;) {
        while (*cursor == ' ') ++cursor;
        if (*cursor == '\0') break;
        uint32_t op_length = 0;
        int op = script_cat_operator(cursor, &op_length);
        if (op != 0) {
            if (pending_operator != 0 || !seen_operand) {
                console_write_text("*CAT, *BCAT and *TCAT need a value on each side.\n");
                return -1;
            }
            pending_operator = op;
            cursor += op_length;
            continue;
        }
        char operand[96];
        uint32_t operand_length = 0;
        if (*cursor == '\'') {
            ++cursor;
            for (;;) {
                if (*cursor == '\0') {
                    console_write_text("Unterminated quoted text.\n");
                    return -1;
                }
                if (*cursor == '\'') {
                    if (cursor[1] != '\'') break;
                    ++cursor;
                }
                if (operand_length + 1U >= sizeof(operand)) goto too_long;
                operand[operand_length++] = *cursor++;
            }
            ++cursor;
            operand[operand_length] = '\0';
        } else {
            char word[96];
            uint32_t word_length = 0;
            int in_function = 0;
            while ((*cursor != ' ' || in_function) && *cursor != '\0') {
                if (script_is_function(cursor)) in_function = 1;
                if (*cursor == ')') in_function = 0;
                if (word_length + 1U >= sizeof(word)) goto too_long;
                word[word_length++] = *cursor++;
            }
            word[word_length] = '\0';
            if (script_substitute(word, operand) != 0) return -1;
            while (operand[operand_length] != '\0') ++operand_length;
        }
        if (pending_operator == 0 && seen_operand) {
            console_write_text("Join values with *CAT, *BCAT or *TCAT.\n");
            return -1;
        }
        if (pending_operator == 2 || pending_operator == 3)
            while (length != 0 && out[length - 1U] == ' ') --length;
        if (pending_operator == 2) {
            if (length + 1U >= 96U) goto too_long;
            out[length++] = ' ';
        }
        for (uint32_t n = 0; n < operand_length; ++n) {
            if (length + 1U >= 96U) goto too_long;
            out[length++] = operand[n];
        }
        pending_operator = 0;
        seen_operand = 1;
    }
    if (pending_operator != 0) {
        console_write_text("*CAT, *BCAT and *TCAT need a value on each side.\n");
        return -1;
    }
    out[length] = '\0';
    return 1;
too_long:
    console_failure(OPEN400I_MSG_TOOLONG, "Joined value is too long.\n");
    return -1;
}

/* Parses VAR(&NAME) into an upper-case name; returns its length or 0. */
static uint32_t script_var_argument(const char *arguments,
                                    char name[SCRIPT_VAR_NAME_BYTES])
{
    char raw[16];
    int length = script_keyword_value(arguments, "VAR", raw, sizeof(raw));
    if (length < 2 || raw[0] != '&' ||
        (uint32_t)length - 1U >= SCRIPT_VAR_NAME_BYTES) return 0;
    for (int i = 1; i < length; ++i) {
        char c = script_upper(raw[i]);
        if (!script_var_name_byte(c, i == 1)) return 0;
        name[i - 1] = c;
    }
    name[length - 1] = '\0';
    return (uint32_t)length - 1U;
}

static int script_condition(const char *condition);

/* Handles DCL and CHGVAR. Returns 1 if handled, 0 if not a variable step, -1 on error. */
static int script_variable_step(const char *line)
{
    const char *arguments;
    int declare;
    if ((arguments = command_argument(line, "DCL")) != 0) declare = 1;
    else if ((arguments = command_argument(line, "CHGVAR")) != 0) declare = 0;
    else return 0;
    char name[SCRIPT_VAR_NAME_BYTES];
    uint32_t name_length = script_var_argument(arguments, name);
    if (name_length == 0) {
        console_write_text("Expected VAR(&name): & then 1-10 of A-Z, 0-9, _.\n");
        return -1;
    }
    char raw[96];
    char value[96];
    int raw_length = script_keyword_value(arguments, "VALUE", raw, sizeof(raw));
    int value_quoted = script_value_was_quoted;
    if (raw_length == -2 || (!declare && raw_length < 0)) {
        console_write_text(declare ? "Malformed VALUE(...).\n"
                                   : "Usage: CHGVAR VAR(&name) VALUE(text)\n");
        return -1;
    }
    if (raw_length < 0) raw[0] = '\0';
    if (script_substitute(raw, value) != 0) return -1;
    uint32_t value_length = 0;
    while (value[value_length] != '\0') ++value_length;
    int index = script_var_find(name, name_length);
    uint32_t limit;
    uint32_t places = 0;
    int decimal;
    if (declare) {
        char option[16];
        int option_length = script_keyword_value(arguments, "TYPE", option, sizeof(option));
        /* decimal: 0 *CHAR, 1 *DEC, 2 *LGL ('0' or '1'). */
        decimal = option_length < 0 ? 0
                : command_equals(option, "*DEC") ? 1
                : command_equals(option, "*LGL") ? 2 : 0;
        if (option_length == -2 ||
            (option_length >= 0 && decimal == 0 && !command_equals(option, "*CHAR"))) {
            console_failure(OPEN400I_MSG_INPUT, "TYPE must be *CHAR, *DEC or *LGL.\n");
            return -1;
        }
        /* *CHAR: LEN 1-32 (default 32); *DEC: 1-9 digits (default 9), or
         * LEN(digits places) with up to 15 digits; *LGL: 1. */
        limit = decimal == 1 ? 9U : decimal == 2 ? 1U : SCRIPT_VAR_VALUE_BYTES - 1U;
        option_length = script_keyword_value(arguments, "LEN", option, sizeof(option));
        if (decimal == 1 && option_length > 0) {
            uint32_t space = 0;
            while (option[space] != '\0' && option[space] != ' ') ++space;
            if (option[space] == ' ') {
                option[space] = '\0';
                const char *after = option + space + 1U;
                while (*after == ' ') ++after;
                uint32_t value = 0, count = 0;
                while (after[count] >= '0' && after[count] <= '9' && count < 3U)
                    value = value * 10U + (uint32_t)(after[count++] - '0');
                uint32_t declared = 0;
                if (count == 0 || after[count] != '\0' || !parse_job_id(option, &declared) ||
                    declared == 0 || declared > OPEN400I_DECIMAL_MAX_DIGITS ||
                    value > declared) {
                    console_write_text("LEN(digits places) for *DEC: 1-15 digits, 0 to that many places.\n");
                    return -1;
                }
                places = value;
                option_length = -1;
                limit = declared;
            }
        }
        if (option_length >= 0 || option_length == -2) {
            uint32_t declared = 0;
            if (option_length == -2 || !parse_job_id(option, &declared) ||
                declared == 0 || declared > limit) {
                console_write_text(decimal == 1 ? "LEN must be 1-9 for *DEC.\n"
                                   : decimal == 2 ? "LEN must be 1 for *LGL.\n"
                                   : "LEN must be 1-32.\n");
                return -1;
            }
            limit = declared;
        }
        if (index >= 0) {
            console_write_text("Variable already declared.\n");
            return -1;
        }
        if (script_var_count >= SCRIPT_VAR_MAX) {
            console_write_text("Too many variables (16 per job).\n");
            return -1;
        }
        if (decimal && raw_length < 0) {
            value[0] = '0';
            value[1] = '\0';
            value_length = 1;
        }
    } else {
        if (index < 0) {
            console_write_text("Variable not declared: &");
            console_write_text(name);
            console_write_text("\n");
            return -1;
        }
        limit = script_var_limits[index];
        decimal = script_var_decimal[index];
        places = script_var_scale[index];
    }
    if (!decimal && raw_length > 0 && !value_quoted) {
        int joined = script_concatenate(raw, value);
        if (joined < 0) return -1;
        if (joined > 0) {
            value_length = 0;
            while (value[value_length] != '\0') ++value_length;
        }
    }
    if (decimal == 2) {
        /* *LGL: '0', '1', or a condition such as &A *EQ x (as in COND). */
        if (!(value_length == 1 && (value[0] == '0' || value[0] == '1'))) {
            int truth = script_condition(value);
            if (truth < 0) {
                console_failure(OPEN400I_MSG_INPUT, "A *LGL value must be '0', '1' or a condition.\n");
                return -1;
            }
            value[0] = truth ? '1' : '0';
            value[1] = '\0';
            value_length = 1;
        }
    } else if (decimal && (places != 0 || script_has_point(value))) {
        /* Decimal places (2026-12-06): exact, cut to the variable's places. */
        int computed = script_fixed_expression(value, limit, places, value, &value_length);
        if (computed <= 0) {
            if (computed == 0)
                console_failure(OPEN400I_MSG_INPUT, "A *DEC value must be a number or a + - * / b.\n");
            return -1;
        }
    } else if (decimal) {
        int32_t number = 0;
        int computed = script_decimal_expression(value, &number);
        if (computed <= 0) {
            if (computed == 0)
                console_failure(OPEN400I_MSG_INPUT, "A *DEC value must be an integer or a + - * / b.\n");
            return -1;
        }
        int32_t bound = 1;
        for (uint32_t d = 0; d < limit; ++d) bound *= 10;
        if (number >= bound || number <= -bound) {
            console_write_text("Result has more digits than LEN.\n");
            return -1;
        }
        value_length = script_format_integer(number, value);
    } else if (value_length > limit) {
        console_failure(OPEN400I_MSG_TOOLONG, "VALUE is longer than the variable.\n");
        return -1;
    }
    if (declare) {
        index = (int)script_var_count++;
        for (uint32_t n = 0; n < SCRIPT_VAR_NAME_BYTES; ++n)
            script_var_names[index][n] = name[n];
        script_var_limits[index] = limit;
        script_var_decimal[index] = (uint8_t)decimal;
        script_var_scale[index] = (uint8_t)places;
    }
    for (uint32_t n = 0; n < value_length; ++n)
        script_var_values[index][n] = value[n];
    script_var_values[index][value_length] = '\0';
    script_var_lengths[index] = value_length;
    return 1;
}

/* The job a script is running as, for RTVJOBA. */
static uint32_t script_job_user_id;
static uint32_t script_job_number;

/* Stores text in the variable "&NAME"; 1, or 0 after printing why. */
static int script_store_reference(const char *reference, const char *text,
                                  uint32_t text_length)
{
    uint32_t length = 0;
    while (reference[length] != '\0') ++length;
    int index = length >= 2U && reference[0] == '&'
        ? script_var_find(reference + 1, length - 1U) : -1;
    if (index < 0) {
        console_failure(OPEN400I_MSG_INPUT, "RTNVAL() needs a declared variable.\n");
        return 0;
    }
    if (script_var_decimal[index] != 0) {
        console_failure(OPEN400I_MSG_INPUT, "RTNVAL() needs a *CHAR variable.\n");
        return 0;
    }
    if (text_length > script_var_limits[index]) {
        console_failure(OPEN400I_MSG_TOOLONG, "Value is longer than the variable.\n");
        return 0;
    }
    for (uint32_t n = 0; n < text_length; ++n) script_var_values[index][n] = text[n];
    script_var_values[index][text_length] = '\0';
    script_var_lengths[index] = text_length;
    return 1;
}

/*
 * Stores text in the variable named by keyword (as KEYWORD(&name)) in
 * arguments. Returns 1 if stored, 0 if the keyword is absent, -1 on error.
 */
static int script_store_index(uint32_t index, const char *text, uint32_t text_length);

static int script_store_keyword(const char *arguments, const char *keyword,
                                const char *text, uint32_t text_length)
{
    char raw[16];
    int got = script_keyword_value(arguments, keyword, raw, sizeof(raw));
    if (got == -1) return 0;
    int index = -1;
    if (got >= 2 && raw[0] == '&')
        index = script_var_find(raw + 1, (uint32_t)got - 1U);
    if (index < 0) {
        console_write_text(keyword);
        console_failure(OPEN400I_MSG_INPUT, "() needs a declared variable.\n");
        return -1;
    }
    return script_store_index((uint32_t)index, text, text_length);
}

/* Stores text in variable `index` with the type and length checks of
 * script_store_keyword(): 1, or -1 after printing why. */
static int script_store_index(uint32_t index, const char *text, uint32_t text_length)
{
    /* A *DEC variable's LEN counts digits, so a leading '-' is extra. */
    uint32_t sign = script_var_decimal[index] == 1U && text_length != 0 && text[0] == '-';
    char scaled[48];
    if (script_var_decimal[index] == 1U && script_var_scale[index] != 0U) {
        /* LEN(digits places): any number that fits, cut to the places. */
        char copy[SCRIPT_VAR_VALUE_BYTES];
        uint32_t n = 0;
        for (; n < text_length && n + 1U < sizeof(copy); ++n) copy[n] = text[n];
        copy[n] = '\0';
        struct open400i_decimal number;
        if (n != text_length || !open400i_decimal_parse(copy, &number) ||
            !open400i_decimal_fit(&number, script_var_limits[index], script_var_scale[index])) {
            console_write_text("Value is not a number that fits the *DEC variable's LEN.\n");
            return -1;
        }
        text_length = open400i_decimal_format(&number, scaled);
        text = scaled;
        sign = 0;
    } else if (script_var_decimal[index] != 0U) {
        /* A *DEC (or *LGL) variable must keep a value of its type. */
        char copy[SCRIPT_VAR_VALUE_BYTES];
        int32_t number = 0;
        uint32_t n = 0;
        for (; n < text_length && n + 1U < sizeof(copy); ++n) copy[n] = text[n];
        copy[n] = '\0';
        int ok = n == text_length && script_parse_integer(copy, &number) &&
                 (script_var_decimal[index] == 1U || number == 0 || number == 1);
        if (!ok) {
            console_write_text(script_var_decimal[index] == 1U
                ? "Value is not a whole number, as a *DEC variable needs.\n"
                : "Value is not 0 or 1, as a *LGL variable needs.\n");
            return -1;
        }
    }
    if (text_length - sign > script_var_limits[index] && text != scaled) {
        console_failure(OPEN400I_MSG_TOOLONG, "Value is longer than the variable.\n");
        return -1;
    }
    for (uint32_t n = 0; n < text_length; ++n) script_var_values[index][n] = text[n];
    script_var_values[index][text_length] = '\0';
    script_var_lengths[index] = text_length;
    return 1;
}

/*
 * Display files (2026-12-06): a small, original take on 5250-style
 * screens for a serial console with ANSI cursor control. A display file
 * is an ordinary object (CRTOBJ / ADDLINE) holding lines separated by ';'
 * or newlines:
 *   TEXT row col 'text' [attr]      constant text
 *   IN   name row col An|Sn [attr]  input field for script variable &name
 *   OUT  name row col An|Sn [attr]  output field showing &name
 *   SFL  row rows lib/file [SELECT opt key]
 *                                   a list of the file's records, one per
 *                                   row, a page of `rows` at a time; with
 *                                   SELECT each row has an option field in
 *                                   column 2 (2026-12-10), and Enter puts the
 *                                   first option typed in variable opt and
 *                                   that record's first field in key
 * attr is HI (bright), RI (reverse image) or UL (underline). Rows are 1-24
 * and columns 1-80; a field must end by column 80; a list needs rows
 * row..row+rows (the last for "More..." / "Bottom") within 1-24, and a
 * screen has at most one list. The script step SNDRCVF DSPF(lib/name)
 * [FKEY(&k)] [MODE(*BLOCK)] clears the screen, draws the lines (an IN
 * field shows its variable's value padded with '_'), then reads the IN
 * fields. By default they are read one at a time in the order written: the
 * operator types a value and presses Enter (an empty entry keeps the shown
 * value). With MODE(*BLOCK) the cursor moves between fields with Tab or
 * Down (next) and Shift-Tab or Up (previous), typing in a field replaces
 * its value (Backspace edits it instead), and Enter submits every field at
 * once. A number field must hold digits with an optional '-'; otherwise
 * the message on row 24 says so and that field is read again. F7 / F8 (or
 * Page Up / Page Down) show the previous / next page of the list. F3 or F12
 * end the screen at once, leaving the variables as they were; FKEY(&k)
 * receives ENTER, F3 or F12. SNDF DSPF(lib/name) only draws. Unlike IBM i
 * there is no DDS, no record formats, indicators, colours, subfile
 * selection options or input-capable subfiles, the list shows each record
 * as stored (cut to 80 columns), and only the console running RUNJOB shows
 * screens.
 */
#define SCREEN_MAX_ITEMS 24U
#define SCREEN_SOURCE_BYTES 2048U
static char screen_source[SCREEN_SOURCE_BYTES];
static char screen_kind[SCREEN_MAX_ITEMS];       /* T, I, O or L (list) */
static char screen_type[SCREEN_MAX_ITEMS];       /* A or S (fields) */
static uint8_t screen_row[SCREEN_MAX_ITEMS];
static uint8_t screen_col[SCREEN_MAX_ITEMS];
static uint8_t screen_length[SCREEN_MAX_ITEMS];  /* list: rows per page */
static uint8_t screen_attr[SCREEN_MAX_ITEMS];    /* SGR code: 0, 1, 4 or 7 */
static int8_t screen_var[SCREEN_MAX_ITEMS];      /* variable index (fields) */
static uint16_t screen_text_at[SCREEN_MAX_ITEMS]; /* TEXT, list: offset in source */
static char screen_list_file[OPEN400I_OBJECT_NAME_BYTES];
static uint32_t screen_list_length;
static uint32_t screen_list_page;
/* SFL ... SELECT opt key: the variables, and the option fields, which are
 * items of kind 'P' (one per list row) after the display file's own. */
static int screen_pick_opt = -1, screen_pick_key = -1;
static uint32_t screen_pick_first, screen_pick_rows;

static int pf_load(uint32_t user_id, const char *name, uint32_t length);

static void screen_cursor(uint32_t row, uint32_t col)
{
    char text[12];
    uint32_t n = 0;
    text[n++] = '\x1b';
    text[n++] = '[';
    if (row >= 10U) text[n++] = (char)('0' + row / 10U);
    text[n++] = (char)('0' + row % 10U);
    text[n++] = ';';
    if (col >= 10U) text[n++] = (char)('0' + col / 10U);
    text[n++] = (char)('0' + col % 10U);
    text[n++] = 'H';
    console_write_bytes(text, n);
}

/* Next space-separated word of a line (a 'quoted' word may hold spaces). */
static uint32_t screen_word(const char **cursor, const char *end, char *out, uint32_t capacity,
                            int *quoted)
{
    const char *p = *cursor;
    while (p < end && *p == ' ') ++p;
    uint32_t n = 0;
    *quoted = p < end && *p == '\'';
    if (*quoted) {
        ++p;
        while (p < end && *p != '\'') {
            if (n + 1U < capacity) out[n] = *p;
            ++n;
            ++p;
        }
        if (p < end) ++p;
    } else {
        while (p < end && *p != ' ') {
            if (n + 1U < capacity) out[n] = *p;
            ++n;
            ++p;
        }
    }
    *cursor = p;
    if (n >= capacity) return capacity; /* too long */
    out[n] = '\0';
    return n;
}

/* HI, RI or UL: the SGR code (1, 7, 4), else 0. */
static uint8_t screen_attribute(const char *word)
{
    if (command_equals(word, "HI")) return 1U;
    if (command_equals(word, "RI")) return 7U;
    if (command_equals(word, "UL")) return 4U;
    return 0;
}

/* Parses screen_source (length bytes); returns the item count or -1. */
static int screen_parse(uint32_t length)
{
    uint32_t count = 0, line = 0, lists = 0;
    screen_pick_opt = -1;
    screen_pick_key = -1;
    screen_pick_rows = 0;
    for (uint32_t start = 0; start < length;) {
        uint32_t end = start;
        while (end < length && screen_source[end] != ';' && screen_source[end] != '\n') ++end;
        if (end == start) { /* an empty line (ADDLINE ends lines with a newline) */
            ++start;
            continue;
        }
        ++line;
        const char *p = screen_source + start;
        const char *stop = screen_source + end;
        char word[40];
        int quoted = 0;
        uint32_t got = screen_word(&p, stop, word, sizeof(word), &quoted);
        int ok = got > 0 && got < sizeof(word) && count < SCREEN_MAX_ITEMS;
        char kind = 0;
        if (ok && command_equals(word, "TEXT")) kind = 'T';
        else if (ok && command_equals(word, "IN")) kind = 'I';
        else if (ok && command_equals(word, "OUT")) kind = 'O';
        else if (ok && command_equals(word, "SFL")) kind = 'L';
        ok = ok && kind != 0;
        if (ok && kind == 'L') {
            /* SFL row rows lib/file */
            int32_t row = 0, rows = 0;
            ok = screen_word(&p, stop, word, sizeof(word), &quoted) < sizeof(word) &&
                 script_parse_integer(word, &row) && row >= 1 && row <= 23 &&
                 screen_word(&p, stop, word, sizeof(word), &quoted) < sizeof(word) &&
                 script_parse_integer(word, &rows) && rows >= 1 && row + rows <= 24;
            const char *name_start = p;
            while (name_start < stop && *name_start == ' ') ++name_start;
            got = ok ? screen_word(&p, stop, word, sizeof(word), &quoted) : 0;
            ok = ok && got > 0 && got < OPEN400I_OBJECT_NAME_BYTES && !quoted && lists == 0;
            char file_word[OPEN400I_OBJECT_NAME_BYTES];
            for (uint32_t n = 0; ok && n < got; ++n) file_word[n] = word[n];
            while (ok && p < stop && *p == ' ') ++p;
            if (ok && p < stop) {
                /* SELECT opt key: two declared variables. */
                uint32_t w = screen_word(&p, stop, word, sizeof(word), &quoted);
                ok = w > 0 && w < sizeof(word) && command_equals(word, "SELECT");
                for (int v = 0; ok && v < 2; ++v) {
                    w = screen_word(&p, stop, word, sizeof(word), &quoted);
                    int index = w > 0 && w < sizeof(word) && word[0] != '&' ? script_var_find(word, w) : -1;
                    ok = index >= 0;
                    if (v == 0) screen_pick_opt = index;
                    else screen_pick_key = index;
                }
                while (ok && p < stop && *p == ' ') ++p;
                if (ok) screen_pick_rows = (uint32_t)rows;
            }
            if (!ok || p != stop) {
                console_write_text("Display file line ");
                console_write_u32(line);
                console_write_text(" is not SFL row rows lib/file [SELECT opt key] (rows 1-23, row + rows at most 24, one list,\n"
                                   "  opt and key declared variables).\n");
                return -1;
            }
            for (uint32_t n = 0; n < got; ++n) word[n] = file_word[n];
            screen_kind[count] = 'L';
            screen_type[count] = 'A';
            screen_row[count] = (uint8_t)row;
            screen_col[count] = 1U;
            screen_length[count] = (uint8_t)rows;
            screen_attr[count] = 0;
            screen_var[count] = -1;
            screen_text_at[count] = (uint16_t)(name_start - screen_source);
            for (uint32_t n = 0; n < got; ++n) screen_list_file[n] = word[n];
            screen_list_length = got;
            ++lists;
            ++count;
            start = end + 1U;
            continue;
        }
        int index = -1;
        if (ok && kind != 'T') {
            got = screen_word(&p, stop, word, sizeof(word), &quoted);
            index = got > 0 && got < sizeof(word) && word[0] != '&'
                ? script_var_find(word, got) : -1;
            if (index < 0) {
                console_write_text("Display file line ");
                console_write_u32(line);
                console_write_text(": field needs a declared variable (name without &).\n");
                return -1;
            }
        }
        int32_t row = 0, col = 0;
        ok = ok && screen_word(&p, stop, word, sizeof(word), &quoted) < sizeof(word) &&
             script_parse_integer(word, &row) && row >= 1 && row <= 24 &&
             screen_word(&p, stop, word, sizeof(word), &quoted) < sizeof(word) &&
             script_parse_integer(word, &col) && col >= 1 && col <= 80;
        uint32_t width = 0;
        char type = 'A';
        if (ok && kind == 'T') {
            const char *text_start = p;
            while (text_start < stop && *text_start == ' ') ++text_start;
            got = screen_word(&p, stop, word, sizeof(word), &quoted);
            ok = got > 0 && got < sizeof(word);
            screen_text_at[count] = (uint16_t)(text_start - screen_source + (quoted ? 1 : 0));
            width = got;
        } else if (ok) {
            got = screen_word(&p, stop, word, sizeof(word), &quoted);
            type = script_upper(word[0]);
            int32_t size = 0;
            ok = got >= 2U && got < sizeof(word) && (type == 'A' || type == 'S') &&
                 script_parse_integer(word + 1, &size) && size >= 1 &&
                 size <= (type == 'A' ? 32 : 9);
            width = (uint32_t)size;
        }
        /* An optional display attribute ends the line. */
        uint8_t attribute = 0;
        while (ok && p < stop && *p == ' ') ++p;
        if (ok && p < stop) {
            got = screen_word(&p, stop, word, sizeof(word), &quoted);
            attribute = got > 0 && got < sizeof(word) && !quoted ? screen_attribute(word) : 0U;
            ok = attribute != 0;
            while (ok && p < stop && *p == ' ') ++p;
        }
        ok = ok && p == stop && (uint32_t)col + width - 1U <= 80U;
        if (!ok) {
            console_write_text("Display file line ");
            console_write_u32(line);
            console_write_text(" is not TEXT row col 'text', IN name row col An|Sn, or OUT name row col An|Sn (row 1-24, col 1-80, A 1-32, S 1-9; then HI, RI or UL).\n");
            return -1;
        }
        screen_kind[count] = kind;
        screen_type[count] = type;
        screen_row[count] = (uint8_t)row;
        screen_col[count] = (uint8_t)col;
        screen_length[count] = (uint8_t)width;
        screen_attr[count] = attribute;
        screen_var[count] = (int8_t)index;
        ++count;
        start = end + 1U;
    }
    if (screen_pick_rows != 0) {
        /* The option fields: one per list row, in column 2. */
        uint32_t list = 0;
        while (screen_kind[list] != 'L') ++list;
        if (count + screen_pick_rows > SCREEN_MAX_ITEMS) {
            console_write_text("A list with SELECT and the other lines make more than 24 items.\n");
            return -1;
        }
        screen_pick_first = count;
        for (uint32_t k = 0; k < screen_pick_rows; ++k) {
            screen_kind[count] = 'P';
            screen_type[count] = 'A';
            screen_row[count] = (uint8_t)(screen_row[list] + k);
            screen_col[count] = 2U;
            screen_length[count] = 1U;
            screen_attr[count] = 4U;
            screen_var[count] = -1;
            ++count;
        }
    }
    return (int)count;
}

/* Live records of the loaded file, in RRN order: the n-th (from 0), or 0. */
static const uint8_t *screen_list_record(uint32_t n)
{
    for (uint32_t rrn = 1; rrn <= record_file.slots; ++rrn) {
        const uint8_t *slot = record_file_slot(rrn);
        if (slot[0] != 1U) continue;
        if (n == 0) return slot + 1;
        --n;
    }
    return 0;
}

/* Draws list item i at page screen_list_page (the file is loaded). */
static void screen_draw_list(uint32_t i)
{
    uint32_t rows = screen_length[i];
    uint32_t first = screen_list_page * rows;
    uint32_t at = screen_pick_rows != 0 ? 4U : 1U;
    uint32_t width = record_file.rcdlen < 81U - at ? record_file.rcdlen : 81U - at;
    for (uint32_t k = 0; k < rows; ++k) {
        screen_cursor(screen_row[i] + k, 1U);
        console_write_bytes("\x1b[2K", 4);
        if (screen_pick_rows != 0 && screen_list_record(first + k) != 0) {
            screen_cursor(screen_row[i] + k, 2U);
            console_write_text("\x1b[4m_\x1b[0m");
            screen_cursor(screen_row[i] + k, at);
        }
        const uint8_t *record = screen_list_record(first + k);
        if (record == 0) continue;
        for (uint32_t n = 0; n < width; ++n) {
            char c = (char)record[n];
            if (c < 32 || c > 126) c = '.';
            console_write_bytes(&c, 1);
        }
    }
    screen_cursor(screen_row[i] + rows, 1U);
    console_write_bytes("\x1b[2K", 4);
    screen_cursor(screen_row[i] + rows, 71U);
    console_write_text(screen_list_record(first + rows) != 0 ? "More..." : "Bottom");
}

/* Draws item i; IN fields are padded with '_', OUT fields with blanks. */
static void screen_draw(uint32_t i)
{
    if (screen_kind[i] == 'L') {
        screen_draw_list(i);
        return;
    }
    if (screen_kind[i] == 'P') return; /* drawn with the list */
    screen_cursor(screen_row[i], screen_col[i]);
    if (screen_attr[i] != 0) {
        char sgr[4] = {'\x1b', '[', (char)('0' + screen_attr[i]), 'm'};
        console_write_bytes(sgr, 4);
    }
    if (screen_kind[i] == 'T') {
        console_write_bytes(screen_source + screen_text_at[i], screen_length[i]);
    } else {
        uint32_t index = (uint32_t)screen_var[i];
        uint32_t shown = script_var_lengths[index] < screen_length[i]
            ? script_var_lengths[index] : screen_length[i];
        console_write_bytes(script_var_values[index], shown);
        for (uint32_t n = shown; n < screen_length[i]; ++n)
            console_write_bytes(screen_kind[i] == 'I' ? "_" : " ", 1);
    }
    if (screen_attr[i] != 0) console_write_bytes("\x1b[0m", 4);
}

/*
 * Reads keys for one field with the cursor at its end. *length is the
 * field's current text (out holds it); Enter, Tab, arrows and function keys
 * end the read. In block mode the first typed character replaces the whole
 * value. Returns SCREEN_ENTER or one of the other SCREEN_ codes.
 */
#define SCREEN_ENTER 0
#define SCREEN_F3 (-3)
#define SCREEN_F7 (-7)
#define SCREEN_F8 (-8)
#define SCREEN_F12 (-12)
#define SCREEN_NEXT (-20)
#define SCREEN_PREV (-21)
#define SCREEN_F5 (-5)
#define SCREEN_F6 (-6)
#define SCREEN_F11 (-11)
#define SCREEN_F4 (-4)
#define SCREEN_F1 (-1)
#define SCREEN_F9 (-9)
static int screen_extra_keys; /* F5, F6 and F11 end a read (work-with screens) */
static int screen_prompt_key; /* F4 ends a read (the menus' command line) */
static int screen_read_field(char *out, uint32_t width, uint32_t *length, int block)
{
    uint32_t escape = 0; /* bytes of an escape sequence seen so far */
    char sequence[6];
    int fresh = block;
    /* Show the cursor and reset underline: the test harness waits for this. */
    console_write_bytes("\x1b[?25h\x1b[24m", 11);
    for (;;) {
        uint8_t character = 0;
        if (!console_read_char(&character)) {
            console_idle();
            continue;
        }
        if (escape != 0) {
            sequence[escape - 1U] = (char)character;
            ++escape;
            if (escape == 3U && sequence[0] == 'O') {
                if (sequence[1] == 'R') return SCREEN_F3;
                if (screen_prompt_key && sequence[1] == 'S') return SCREEN_F4;
                if ((screen_prompt_key || screen_extra_keys) && sequence[1] == 'P')
                    return SCREEN_F1;
                escape = 0;
            } else if (escape == 3U && sequence[0] == '[' &&
                       (character == 'A' || character == 'B' || character == 'Z')) {
                if (character == 'B') return SCREEN_NEXT;
                return SCREEN_PREV;
            } else if (escape >= 3U && sequence[0] == '[' && character == '~') {
                uint32_t code = 0;
                for (uint32_t n = 1; n + 2U < escape; ++n) {
                    char d = sequence[n];
                    if (d < '0' || d > '9') { code = 0; break; }
                    code = code * 10U + (uint32_t)(d - '0');
                }
                escape = 0;
                if (code == 13U) return SCREEN_F3;
                if (code == 24U) return SCREEN_F12;
                if (screen_prompt_key && code == 14U) return SCREEN_F4;
                if ((screen_prompt_key || screen_extra_keys) && code == 11U) return SCREEN_F1;
                if (screen_prompt_key && code == 20U) return SCREEN_F9;
                if (code == 18U || code == 5U) return SCREEN_F7;
                if (code == 19U || code == 6U) return SCREEN_F8;
                if (screen_extra_keys && code == 15U) return SCREEN_F5;
                if (screen_extra_keys && code == 17U) return SCREEN_F6;
                if (screen_extra_keys && code == 23U) return SCREEN_F11;
            } else if (escape > 5U || (sequence[0] != 'O' && sequence[0] != '[')) {
                escape = 0;
            }
            continue;
        }
        if (character == 27U) {
            escape = 1;
            continue;
        }
        if (character == '\r' || character == '\n') {
            out[*length] = '\0';
            return SCREEN_ENTER;
        }
        if (character == '\t') {
            out[*length] = '\0';
            return SCREEN_NEXT;
        }
        if (character == 8U || character == 127U) {
            fresh = 0;
            if (*length != 0) {
                --*length;
                console_write_bytes("\b_\b", 3);
            }
            continue;
        }
        if (character < 32U || character > 126U) continue;
        if (fresh) {
            /* Block mode: typing replaces the shown value. */
            fresh = 0;
            for (uint32_t n = 0; n < *length; ++n) console_write_bytes("\b", 1);
            for (uint32_t n = 0; n < width; ++n) console_write_bytes("_", 1);
            for (uint32_t n = 0; n < width; ++n) console_write_bytes("\b", 1);
            *length = 0;
        }
        if (*length >= width) continue;
        out[(*length)++] = (char)character;
        console_write_bytes((const char *)&character, 1);
    }
}

/*
 * Menus (2026-12-06): full-screen, numbered menus in the style of a
 * midrange terminal, with Open400i's own layout and wording. A 5250
 * session gets them right after sign-on; MENU (or GO MAIN) shows them on
 * any console. A selection runs a command, puts a command on the command
 * line to finish, or opens another menu; anything else typed on the
 * command line runs as a command. F3 leaves the menus, F12 goes back.
 * The tables hold characters only: initialized pointers in kernel data
 * are not relocated.
 */
#define MENU_RUN 0U
#define MENU_PROMPT 1U   /* the command goes on the command line to complete */
#define MENU_OPEN 2U     /* opens menus[target] */
#define MENU_WORK 3U     /* a work-with list, work_kinds[target] */
#define MENU_MESSAGES 4U /* the message screen */
#define MENU_SEND 5U     /* the send-a-message screen */

struct menu_item {
    uint8_t number;
    uint8_t kind;
    uint8_t target;
    char text[45];
    char command[40];
};

struct menu {
    char name[10];
    char title[36];
    uint32_t count;
    struct menu_item items[11];
};

static const struct menu menus[8] = {
    {"MAIN", "Open400i Main Menu", 11, {
        {1, MENU_OPEN, 1, "Libraries and objects", ""},
        {2, MENU_OPEN, 2, "Jobs and job logs", ""},
        {3, MENU_OPEN, 3, "Messages", ""},
        {4, MENU_OPEN, 4, "Database and SQL", ""},
        {5, MENU_OPEN, 5, "User profiles and security", ""},
        {6, MENU_OPEN, 6, "System status and network", ""},
        {7, MENU_RUN, 0, "Show all commands", "HELP"},
        {8, MENU_RUN, 0, "About Open400i", "ABOUT"},
        {9, MENU_RUN, 0, "Support this project and donate", "SUPPORT"},
        {10, MENU_OPEN, 7, "Programs and languages", ""},
        {90, MENU_RUN, 0, "Sign off", "SIGNOFF"}}},
    {"LIBOBJ", "Libraries and Objects", 8, {
        {1, MENU_WORK, 0, "Work with libraries", ""},
        {2, MENU_WORK, 1, "Work with objects", ""},
        {3, MENU_PROMPT, 0, "Create a library", "CRTLIB "},
        {4, MENU_PROMPT, 0, "Display an object", "DSPOBJ "},
        {5, MENU_PROMPT, 0, "Create an object", "CRTOBJ "},
        {6, MENU_PROMPT, 0, "Save a library to a save file", "SAVLIB LIB() SAVF()"},
        {7, MENU_PROMPT, 0, "Display object authority", "DSPOBJAUT "},
        {8, MENU_WORK, 7, "Work with data queues", ""}}},
    {"JOBS", "Jobs and Job Logs", 7, {
        {1, MENU_WORK, 2, "Work with the job queue", ""},
        {2, MENU_WORK, 3, "Work with job history and logs", ""},
        {3, MENU_PROMPT, 0, "Display a job log", "DSPJOB "},
        {4, MENU_PROMPT, 0, "Submit a job", "SBMJOB "},
        {5, MENU_RUN, 0, "Run the next ready job", "RUNJOB"},
        {6, MENU_RUN, 0, "Run all ready jobs", "RUNJOB *ALL"},
        {7, MENU_WORK, 8, "Work with spooled output", ""}}},
    {"MSGS", "Messages", 4, {
        {1, MENU_MESSAGES, 0, "Work with your messages", ""},
        {2, MENU_SEND, 0, "Send a message", ""},
        {3, MENU_RUN, 0, "Clear your messages", "CLRMSGQ"},
        {4, MENU_RUN, 0, "Display message descriptions", "DSPMSGD"}}},
    {"SQL", "Database and SQL", 7, {
        {1, MENU_PROMPT, 0, "Run an SQL statement", "SQL "},
        {2, MENU_PROMPT, 0, "Query a table", "SQL SELECT * FROM "},
        {3, MENU_PROMPT, 0, "Create a table", "SQL CREATE TABLE "},
        {4, MENU_PROMPT, 0, "Display a file's records", "DSPPFM "},
        {5, MENU_PROMPT, 0, "Display a file's fields", "DSPFFD "},
        {6, MENU_RUN, 0, "Show the SQL statements", "HELP SQL"},
        {7, MENU_WORK, 6, "Work with database files", ""}}},
    {"SECURITY", "User Profiles and Security", 6, {
        {1, MENU_WORK, 4, "Work with user profiles", ""},
        {2, MENU_RUN, 0, "Display your profile", "DSPUSRPRF"},
        {3, MENU_RUN, 0, "Change your password", "CHGPWD"},
        {4, MENU_RUN, 0, "Display password rules", "DSPPWDRULE"},
        {5, MENU_RUN, 0, "Display the security audit log", "DSPAUDLOG"},
        {6, MENU_PROMPT, 0, "Create a user profile", "CRTUSRPRF "}}},
    {"STATUS", "System Status and Network", 5, {
        {1, MENU_RUN, 0, "Display system status", "DSPSYSSTS"},
        {2, MENU_RUN, 0, "Display the date and time", "DSPTIME"},
        {3, MENU_RUN, 0, "Display the network status", "NETSTAT"},
        {4, MENU_PROMPT, 0, "Ping an address", "PING 10.0.2.2"},
        {5, MENU_RUN, 0, "Display the time limit", "DSPTIMLMT"}}},
    {"PROGRAMS", "Programs and Languages", 9, {
        {1, MENU_WORK, 5, "Work with stream files", ""},
        {2, MENU_PROMPT, 0, "Call a program", "CALL "},
        {3, MENU_PROMPT, 0, "Compile a C program", "CRTBNDC PGM() SRCSTMF()"},
        {4, MENU_PROMPT, 0, "Compile a COBOL program", "CRTBNDCBL PGM() SRCSTMF()"},
        {5, MENU_PROMPT, 0, "Compile an RPG program", "CRTBNDRPG PGM() SRCSTMF()"},
        {6, MENU_PROMPT, 0, "Compile COBOL with embedded SQL", "CRTSQLCBL PGM() SRCSTMF()"},
        {7, MENU_PROMPT, 0, "Compile RPG with embedded SQL", "CRTSQLRPG PGM() SRCSTMF()"},
        {8, MENU_PROMPT, 0, "Edit a stream file", "EDTSTMF "},
        {9, MENU_RUN, 0, "Show help for the compilers", "HELP LANGUAGES"}}},
};

static uint32_t menu_stack[4];
static uint32_t menu_depth;
static int menu_pause;
static char menu_line[80];
static uint32_t menu_line_length;
static char menu_note[80];

static void menu_text_at(uint32_t row, uint32_t col, const char *text)
{
    screen_cursor(row, col);
    console_write_text(text);
}

static void menu_number(uint32_t value)
{
    char digits[3];
    digits[0] = value >= 10U ? (char)('0' + value / 10U) : ' ';
    digits[1] = (char)('0' + value % 10U);
    digits[2] = '\0';
    console_write_text(digits);
}

static void menu_set_note(const char *text)
{
    uint32_t n = 0;
    while (text[n] != '\0' && n + 1U < sizeof(menu_note)) {
        menu_note[n] = text[n];
        ++n;
    }
    menu_note[n] = '\0';
}

/*
 * QR codes (2026-12-07): QRCODE text, and the link on the SUPPORT screen.
 * kernel/qrcode.c makes the symbol. A console (serial or remote) gets it
 * in Unicode half blocks, two module rows per line, light modules drawn
 * as blocks so it scans on a dark terminal. A 5250 screen has no such
 * characters: there a module is two reverse-image blanks, which fits
 * version 1 (21 modules, up to 17 bytes) with a one-module border in 23
 * rows. Larger codes are shown on the console only.
 */
/* Writes to the serial console alone (not to remote or 5250 sessions). */
static void serial_write_bytes(const char *bytes, uint64_t length)
{
    while (length != 0) {
        uint64_t packed = 0;
        uint64_t count = length < 8 ? length : 8;
        for (uint64_t i = 0; i < count; ++i)
            packed |= (uint64_t)(uint8_t)bytes[i] << (56U - 8U * i);
        console_write_word(packed, count);
        bytes += count;
        length -= count;
    }
}

static void qr_console(const uint8_t modules[QR_MAX_MODULES][QR_MAX_MODULES], uint32_t size,
                       int serial_only)
{
    /* No function pointer: the kernel moves itself at boot, and an address
     * taken from a function can be the one before the move. */
#define write(b, n) (serial_only ? serial_write_bytes((b), (n)) : console_write_bytes((b), (n)))
    const int quiet = 2;
    int n = (int)size + 2 * quiet;
    for (int y = 0; y < n; y += 2) {
        for (int x = 0; x < n; ++x) {
            int top_light = 1, bottom_light = 1;
            int mx = x - quiet, my = y - quiet;
            if (mx >= 0 && mx < (int)size && my >= 0 && my < (int)size)
                top_light = !modules[my][mx];
            if (y + 1 >= n) bottom_light = 0;
            else if (mx >= 0 && mx < (int)size && my + 1 >= 0 && my + 1 < (int)size)
                bottom_light = !modules[my + 1][mx];
            if (top_light && bottom_light) write("\xE2\x96\x88", 3);
            else if (top_light) write("\xE2\x96\x80", 3);
            else if (bottom_light) write("\xE2\x96\x84", 3);
            else write(" ", 1);
        }
        write("\n", 1);
    }
#undef write
}

/* Returns 1 when the code was drawn on the 5250 screen (and Enter read). */
static int qr_5250(const uint8_t modules[QR_MAX_MODULES][QR_MAX_MODULES], uint32_t size,
                   const char *caption)
{
    if (!tn5250_active()) return 0;
    if (size + 2U > 23U) {
        /* Taller codes: a 27 x 132 screen, if the emulator has one. */
        static uint8_t light[QR_MAX_MODULES + 2U][QR_MAX_MODULES + 2U];
        uint32_t n = size + 2U;
        if (n > 27U || !tn5250_wide()) return 0;
        for (uint32_t y = 0; y < n; ++y)
            for (uint32_t x = 0; x < n; ++x)
                light[y][x] = (uint8_t)(x == 0 || y == 0 || x > size || y > size ||
                                        !modules[y - 1U][x - 1U]);
        const char *texts[3] = {"QR code", caption, "Press Enter to continue."};
        if (tn5250_wide_blocks(&light[0][0], n, QR_MAX_MODULES + 2U, texts, 3U) != 0) return 0;
        console_write_text("\x1b[2J\x1b[H");
        return 1;
    }
    console_write_text("\x1b[2J\x1b[H");
    for (uint32_t y = 0; y < size + 2U; ++y) {
        screen_cursor(y + 1U, 2U);
        int light_run = 0;
        for (uint32_t x = 0; x < size + 2U; ++x) {
            int light = 1;
            if (x >= 1U && y >= 1U && x <= size && y <= size) light = !modules[y - 1U][x - 1U];
            if (light && !light_run) console_write_text("\x1b[47m");
            if (!light && light_run) console_write_text("\x1b[0m");
            light_run = light;
            console_write_text("  ");
        }
        console_write_text("\x1b[0m");
    }
    menu_text_at(2U, 52U, "QR code");
    menu_text_at(4U, 52U, caption);
    menu_text_at(22U, 52U, "Press Enter to continue.");
    uint32_t none = 0;
    char unused[1][40];
    (void)tn5250_read_fields(&none, &none, &none, unused, &none, 0U);
    console_write_text("\x1b[2J\x1b[H");
    return 1;
}

static uint8_t qr_modules[QR_MAX_MODULES][QR_MAX_MODULES];

/* Shows text as a QR code; caption (at most 28 characters) goes beside it
 * on a 5250 screen. Returns 1 if a 5250 screen showed it. */
static int qr_show(const char *text, uint32_t length, const char *caption)
{
    uint32_t size = 0;
    int version = qr_encode(text, length, qr_modules, &size);
    if (version == 0) {
        console_write_text("Text too long for a QR code: at most 134 bytes.\n");
        return 0;
    }
    if (qr_5250(qr_modules, size, caption)) return 1;
    if (tn5250_active()) {
        /* Too tall for this 5250 screen: the code goes to the serial
         * console only, so the screen keeps the text above it. */
        console_write_text("A 24 x 80 5250 screen has room for a QR code of up to 17 bytes;\n"
                           "this one is drawn on the system console. Set the emulator to\n"
                           "27 x 132 (terminal type IBM-3477-FC) to see codes of up to\n"
                           "32 bytes, such as the donation link, on the 5250 screen.\n");
        qr_console(qr_modules, size, 1);
        return 0;
    }
    console_write_text("QR code, version ");
    console_write_u32((uint32_t)version);
    console_write_text(" (");
    console_write_u32(size);
    console_write_text(" x ");
    console_write_u32(size);
    console_write_text(" modules):\n");
    qr_console(qr_modules, size, 0);
    return 0;
}


/*
 * Work-with lists (2026-12-06): a list command's output (WRKLIB, WRKOBJ,
 * WRKJOBQ, WRKJOBH, WRKUSRPRF) is caught while it prints, its indented
 * lines become the entries of a full-screen list with an option field
 * each, and the options typed there become commands ("%" is the entry's
 * first word) that the command loop runs one by one before the list is
 * shown again. Messages have their own screens.
 */
#define WORK_MESSAGES 50
#define WORK_ITEMS 64U
#define WORK_PAGE 12U

struct work_kind {
    char name[10];
    char title[30];
    char list[12];
    char header[8];   /* first word of a heading line in the output */
    char column[64];  /* the column heading, if the output has none */
    char legend[64];
    char keys[6];
    char commands[4][24];
};

static const struct work_kind work_kinds[9] = {
    {"WRKLIB", "Work with Libraries", "WRKLIB", "", "Library",
     "4=Delete   5=Work with its objects", "45", {"DLTLIB %", "@OBJ %", "", ""}},
    {"WRKOBJ", "Work with Objects", "WRKOBJ", "OBJECT", "",
     "4=Delete   5=Display   6=Authority", "456", {"DLTOBJ %", "DSPOBJ %", "DSPOBJAUT %", ""}},
    {"WRKJOBQ", "Work with the Job Queue", "WRKJOBQ", "", "Job  Name and status",
     "3=Hold   4=End   6=Release", "346", {"HLDJOB %", "ENDJOB %", "RLSJOB %", ""}},
    {"WRKJOBH", "Work with Job History", "WRKJOBH", "", "Job  Name, exit status and finish time",
     "5=Display the job log", "5", {"DSPJOB %", "", "", ""}},
    {"WRKUSRPRF", "Work with User Profiles", "WRKUSRPRF", "NAME", "",
     "5=Display   7=Disable   8=Enable   9=Reset password", "5789",
     {"DSPUSRPRF %", "CHGUSRPRF % DISABLE", "CHGUSRPRF % ENABLE", "CHGUSRPRF % RESETPWD"}},
    {"WRKSTMF", "Work with Stream Files", "WRKSTMF", "", "Stream file                       Size        Owner",
     "4=Delete   5=Display   7=Compile   9=Call (NAME.PGM)", "4579",
     {"DLTSTMF %", "DSPSTMF %", "#", "!"}},
    {"WRKFILE", "Work with Database Files", "WRKFILE", "FILE", "",
     "4=Delete   5=Records   6=Fields   8=Logical files", "4568",
     {"DLTOBJ %", "DSPPFM %", "DSPFFD %", "DSPDBR %"}},
    {"WRKDTAQ", "Work with Data Queues", "WRKDTAQ", "QUEUE", "",
     "4=Delete   5=Display entries   6=Clear", "456", {"DLTOBJ %", "DSPDTAQ %", "CLRDTAQ %", ""}},
    {"WRKSPLF", "Work with Spooled Files", "WRKSPLF", "SPLF", "",
     "4=Delete   5=Display   6=Print", "456", {"DLTSPLF %", "DSPSPLF %", "PRTSPLF %", ""}},
};

static int work_kind = -1;
static char work_items[WORK_ITEMS][73];
static uint32_t work_item_count;
static char work_column[73];
static char work_filter[12];
static uint32_t work_filter_length;
static uint32_t work_top;
static char work_queue[WORK_PAGE][112];
static uint32_t work_queue_count, work_queue_next;

static void menu_copy(char *out, uint32_t capacity, const char *text)
{
    uint32_t n = 0;
    while (text[n] != '\0' && n + 1U < capacity) {
        out[n] = text[n];
        ++n;
    }
    out[n] = '\0';
}

static char menu_upper(char c)
{
    return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

/* The signed-on profile's user ID (0 before sign-on). */
static uint32_t menu_user_id(void)
{
    if (console_session_profile < 0) return 0;
    return profile_store_get((uint32_t)console_session_profile)->user_id;
}

/* Sets the 5250 message-waiting light; returns the unread count. */
static uint32_t menu_messages_waiting(void)
{
    uint32_t user = menu_user_id();
    uint32_t unread = user != 0 ? msgq_unread(user) : 0;
    tn5250_set_message_light(unread != 0);
    return unread;
}

static void menu_wait_enter(void)
{
    console_write_text("\nPress Enter to continue.\n");
    if (tn5250_active()) {
        /* Any key (Enter, F3, F12...) goes on. */
        uint32_t none = 0;
        char unused[1][40];
        (void)tn5250_read_fields(&none, &none, &none, unused, &none, 0U);
        return;
    }
    tn5250_hint_masked(0);
    for (;;) {
        uint8_t character = 0;
        if (!console_read_char(&character)) {
            console_idle();
            continue;
        }
        if (character == '\r' || character == '\n') break;
    }
}

/* Reads a screen's input fields, on a 5250 session or an ANSI console. */
static int work_read(const uint32_t *rows, const uint32_t *cols, const uint32_t *widths,
                     char values[][40], uint32_t *lengths, uint32_t count)
{
    if (tn5250_active()) {
        tn5250_extra_keys(1);
        int read = tn5250_read_fields(rows, cols, widths, values, lengths, count);
        tn5250_extra_keys(0);
        return read;
    }
    screen_extra_keys = 1;
    uint32_t f = 0;
    int read;
    for (;;) {
        if (count == 0) {
            char none[2];
            uint32_t length = 0;
            screen_cursor(24U, 79U);
            read = screen_read_field(none, 0U, &length, 0);
        } else {
            screen_cursor(rows[f], cols[f]);
            console_write_bytes(values[f], lengths[f]);
            read = screen_read_field(values[f], widths[f], &lengths[f], 0);
        }
        if (count != 0 && read == SCREEN_NEXT) { f = (f + 1U) % count; continue; }
        if (count != 0 && read == SCREEN_PREV) { f = (f + count - 1U) % count; continue; }
        break;
    }
    screen_extra_keys = 0;
    return read;
}

static void work_heading(const char *name, const char *title)
{
    console_write_text("\x1b[2J\x1b[H");
    menu_text_at(1U, 2U, name);
    uint32_t title_length = 0;
    while (title[title_length] != '\0') ++title_length;
    screen_cursor(1U, 41U - title_length / 2U);
    console_write_text("\x1b[1m");
    console_write_text(title);
    console_write_text("\x1b[0m");
    menu_text_at(1U, 63U, "System: OPEN400I");
}

/* Shows the caught output's command again with output catching on. */
static int work_relist(char *command, uint32_t capacity)
{
    menu_copy(command, capacity, work_kinds[work_kind].list);
    work_capture_length = 0;
    work_capture_on = 1;
    work_queue_count = work_queue_next = 0;
    console_write_text("\x1b[2J\x1b[H");
    return 1;
}

static void work_parse(void)
{
    const struct work_kind *kind = &work_kinds[work_kind];
    work_item_count = 0;
    menu_copy(work_column, sizeof(work_column), kind->column);
    uint32_t i = 0;
    while (i < work_capture_length) {
        uint32_t start = i;
        while (i < work_capture_length && work_capture[i] != '\n') ++i;
        uint32_t end = i++;
        if (end > start && work_capture[end - 1U] == '\r') --end;
        if (end < start + 3U || work_capture[start] != ' ' || work_capture[start + 1U] != ' ' ||
            work_capture[start + 2U] == ' ' || work_capture[start + 2U] == '(')
            continue;
        const char *text = work_capture + start + 2U;
        uint32_t length = end - start - 2U;
        if (length > 72U) length = 72U;
        uint32_t word = 0;
        while (word < length && text[word] != ' ') ++word;
        int heading = kind->header[0] != '\0';
        for (uint32_t n = 0; heading && n <= word; ++n)
            if ((n < word ? text[n] : '\0') != kind->header[n]) heading = 0;
        if (heading) {
            for (uint32_t n = 0; n < length; ++n) work_column[n] = text[n];
            work_column[length] = '\0';
            continue;
        }
        int match = 1;
        for (uint32_t n = 0; n < work_filter_length; ++n)
            if (n >= length || menu_upper(text[n]) != menu_upper(work_filter[n])) match = 0;
        if (!match || work_item_count >= WORK_ITEMS) continue;
        for (uint32_t n = 0; n < length; ++n) work_items[work_item_count][n] = text[n];
        work_items[work_item_count][length] = '\0';
        ++work_item_count;
    }
    if (work_top >= work_item_count) work_top = 0;
}

/*
 * Option 7 and 9 on Work with Stream Files (2026-12-07). The program name
 * is the file's last part up to its first dot, in capitals: hello.rpgle
 * compiles into HELLO.PGM, and 9 on HELLO.PGM runs CALL HELLO.
 */
static uint32_t work_program_name(const char *file, uint32_t length, char *name, uint32_t *dot)
{
    uint32_t start = 0;
    for (uint32_t i = 0; i < length; ++i)
        if (file[i] == '/') start = i + 1U;
    uint32_t n = 0;
    while (start + n < length && file[start + n] != '.') {
        char c = menu_upper(file[start + n]);
        if (n >= 10U || !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9' && n != 0))) return 0;
        name[n++] = c;
    }
    name[n] = '\0';
    *dot = start + n;
    return n;
}

static int work_ends_with(const char *file, uint32_t length, uint32_t dot, const char *suffix)
{
    uint32_t n = 0;
    while (suffix[n] != '\0') ++n;
    if (length - dot != n) return 0;
    for (uint32_t i = 0; i < n; ++i)
        if (menu_upper(file[dot + i]) != menu_upper(suffix[i])) return 0;
    return 1;
}

/* Whether a source holds EXEC SQL (any case, any spacing between the words). */
static int work_source_has_sql(const char *file, uint32_t length)
{
    static uint8_t source[65536];
    int got = stream_file_read(menu_user_id(), file, length, 0, source, sizeof(source));
    for (int i = 0; i + 8 <= got; ++i) {
        static const char exec[] = "EXEC";
        uint32_t n = 0;
        while (n < 4U && menu_upper((char)source[i + (int)n]) == exec[n]) ++n;
        if (n != 4U || (i > 0 && source[i - 1] != ' ' && source[i - 1] != '\n' && source[i - 1] != '\t'))
            continue;
        int j = i + 4;
        if (j >= got || (source[j] != ' ' && source[j] != '\t' && source[j] != '\n' && source[j] != '\r')) continue;
        while (j < got && (source[j] == ' ' || source[j] == '\t' || source[j] == '\n' || source[j] == '\r')) ++j;
        if (j + 3 <= got && menu_upper((char)source[j]) == 'S' && menu_upper((char)source[j + 1]) == 'Q' &&
            menu_upper((char)source[j + 2]) == 'L')
            return 1;
    }
    return 0;
}

/* The command for option 7 ('#') or 9 ('!'), or 0 with a note set. */
static int work_stream_command(char pattern, const char *file, uint32_t length, char *out, uint32_t capacity)
{
    char name[12];
    uint32_t dot = 0;
    if (work_program_name(file, length, name, &dot) == 0) {
        menu_set_note("The name before the dot must be 1-10 letters or digits, starting with a letter.");
        return 0;
    }
    const char *command = 0;
    if (pattern == '!') {
        if (!work_ends_with(file, length, dot, ".PGM")) {
            menu_set_note("Option 9 calls a program: a NAME.PGM file.");
            return 0;
        }
        command = "CALL ";
    } else if (work_ends_with(file, length, dot, ".c")) {
        command = "CRTBNDC";
    } else if (work_ends_with(file, length, dot, ".cob") || work_ends_with(file, length, dot, ".cbl")) {
        command = work_source_has_sql(file, length) ? "CRTSQLCBL" : "CRTBNDCBL";
    } else if (work_ends_with(file, length, dot, ".rpgle")) {
        command = work_source_has_sql(file, length) ? "CRTSQLRPG" : "CRTBNDRPG";
    } else {
        menu_set_note("Option 7 compiles .c, .cob, .cbl and .rpgle files.");
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; command[i] != '\0' && n + 1U < capacity; ++i) out[n++] = command[i];
    if (pattern != '!') {
        static const char pgm[] = " PGM(";
        for (uint32_t i = 0; pgm[i] != '\0' && n + 1U < capacity; ++i) out[n++] = pgm[i];
    }
    for (uint32_t i = 0; name[i] != '\0' && n + 1U < capacity; ++i) out[n++] = name[i];
    if (pattern != '!') {
        static const char src[] = ") SRCSTMF(";
        for (uint32_t i = 0; src[i] != '\0' && n + 1U < capacity; ++i) out[n++] = src[i];
        for (uint32_t i = 0; i < length && n + 1U < capacity; ++i) out[n++] = file[i];
        if (n + 1U < capacity) out[n++] = ')';
    }
    out[n] = '\0';
    return 1;
}

/*
 * F9=Retrieve (2026-12-09): the menus' command line keeps the last
 * MENU_RECALL commands run from it. Each F9 shows the one before.
 */
#define MENU_RECALL 10U
static char menu_recall[MENU_RECALL][192];
static uint32_t menu_recall_count;  /* commands kept, at most MENU_RECALL */
static uint32_t menu_recall_next;   /* where the next one goes */
static uint32_t menu_recall_back;   /* F9 presses since the last command */

static void menu_remember(const char *command)
{
    if (command[0] == '\0') return;
    uint32_t newest = (menu_recall_next + MENU_RECALL - 1U) % MENU_RECALL;
    menu_recall_back = 0;
    if (menu_recall_count != 0 && command_equals(menu_recall[newest], command)) return;
    menu_copy(menu_recall[menu_recall_next], sizeof(menu_recall[0]), command);
    menu_recall_next = (menu_recall_next + 1U) % MENU_RECALL;
    if (menu_recall_count < MENU_RECALL) ++menu_recall_count;
}

/*
 * F1 on a menu (2026-12-08): what each option does, and how the command
 * line works.
 */
static void menu_help(const struct menu *menu)
{
    console_write_text("\x1b[2J\x1b[HHelp: ");
    console_write_text(menu->title);
    console_write_text("\n\nType an option number and press Enter, or type any command.\n"
                       "A command name and F4 opens a form for it; a command name and F1\n"
                       "shows its help. F9 brings back earlier commands, newest first.\n"
                       "F12 goes back one menu; F3 leaves the menus.\n\n");
    for (uint32_t i = 0; i < menu->count; ++i) {
        const struct menu_item *item = &menu->items[i];
        console_write_text("  ");
        menu_number(item->number);
        console_write_text(". ");
        console_write_padded(item->text, 36);
        if (item->kind == MENU_OPEN) {
            console_write_text("menu ");
            console_write_text(menus[item->target].name);
        } else if (item->kind == MENU_WORK) {
            console_write_text("list, as ");
            console_write_text(work_kinds[item->target].list);
        } else if (item->kind == MENU_MESSAGES) {
            console_write_text("your messages");
        } else if (item->kind == MENU_SEND) {
            console_write_text("form, as SNDMSG");
        } else {
            console_write_text(item->kind == MENU_PROMPT ? "types " : "runs ");
            console_write_text(item->command);
        }
        console_write_text("\n");
    }
    menu_wait_enter();
}

/* F1 on a work-with screen: the command each option runs. */
static void work_help(const struct work_kind *kind)
{
    console_write_text("\x1b[2J\x1b[HHelp: ");
    console_write_text(kind->title);
    console_write_text("\n\nType an option next to one or more entries, then press Enter.\n"
                       "The commands run one after another, each showing its result.\n\n");
    for (uint32_t i = 0; kind->keys[i] != '\0'; ++i) {
        const char *pattern = kind->commands[i];
        char key[2] = {kind->keys[i], '\0'};
        console_write_text("  ");
        console_write_text(key);
        console_write_text("  ");
        if (pattern[0] == '@') {
            console_write_text("opens Work with Objects for that library");
        } else if (pattern[0] == '#') {
            console_write_text("compiles it: CRTBNDC, CRTBNDCBL, CRTBNDRPG, or CRTSQLCBL/RPG");
        } else if (pattern[0] == '!') {
            console_write_text("calls it: CALL name (a NAME.PGM file)");
        } else {
            console_write_text("runs ");
            for (uint32_t n = 0; pattern[n] != '\0'; ++n) {
                if (pattern[n] == '%') {
                    console_write_text("name");
                } else {
                    char c[2] = {pattern[n], '\0'};
                    console_write_text(c);
                }
            }
        }
        console_write_text("\n");
    }
    console_write_text("\nF5 lists the entries again, F7 and F8 page, F12 goes back.\n"
                       "The same list as a command: ");
    console_write_text(kind->list);
    console_write_text(" (HELP ");
    console_write_text(kind->list);
    console_write_text(" explains it).\n");
    menu_wait_enter();
}

/* The list screen; returns 1 with a command to run, 0 back to the menu. */
static int work_screen(char *command, uint32_t capacity)
{
    const struct work_kind *kind = &work_kinds[work_kind];
    static char options[WORK_PAGE][40];
    uint32_t rows[WORK_PAGE], cols[WORK_PAGE], widths[WORK_PAGE], lengths[WORK_PAGE];
    for (;;) {
        uint32_t waiting = menu_messages_waiting();
        work_heading(kind->name, kind->title);
        menu_text_at(3U, 2U, "Type options, press Enter.");
        menu_text_at(4U, 4U, kind->legend);
        if (work_filter_length != 0) {
            menu_text_at(3U, 50U, "Library: ");
            console_write_bytes(work_filter, work_filter_length - 1U);
        }
        screen_cursor(6U, 2U);
        console_write_text("\x1b[1mOpt  ");
        console_write_text(work_column);
        console_write_text("\x1b[0m");
        uint32_t shown = work_item_count - work_top;
        if (shown > WORK_PAGE) shown = WORK_PAGE;
        for (uint32_t j = 0; j < shown; ++j) {
            rows[j] = 7U + j;
            cols[j] = 3U;
            widths[j] = 1U;
            lengths[j] = 0;
            options[j][0] = '\0';
            if (!tn5250_active()) menu_text_at(7U + j, 3U, "_");
            menu_text_at(7U + j, 7U, work_items[work_top + j]);
        }
        if (work_item_count == 0) menu_text_at(7U, 7U, "(No entries)");
        menu_text_at(20U, 72U, work_top + shown < work_item_count ? "More..." : "Bottom");
        menu_text_at(22U, 2U, "F1=Help   F3=Exit   F5=Refresh   F7/F8=Page   F12=Cancel");
        if (menu_note[0] != '\0') {
            menu_text_at(24U, 2U, menu_note);
            menu_note[0] = '\0';
        } else if (waiting != 0) {
            menu_text_at(24U, 2U, "New messages are waiting: Messages menu, option 1.");
        }
        int read = work_read(rows, cols, widths, options, lengths, shown);
        if (read == SCREEN_F3 || read == SCREEN_F12) {
            work_kind = -1;
            return 0;
        }
        if (read == SCREEN_F5) return work_relist(command, capacity);
        if (read == SCREEN_F1) {
            work_help(kind);
            continue;
        }
        if (read == SCREEN_F7) {
            work_top = work_top >= WORK_PAGE ? work_top - WORK_PAGE : 0;
            continue;
        }
        if (read == SCREEN_F8) {
            if (work_top + WORK_PAGE < work_item_count) work_top += WORK_PAGE;
            continue;
        }
        if (read != SCREEN_ENTER) continue;
        work_queue_count = work_queue_next = 0;
        int bad = 0;
        for (uint32_t j = 0; j < shown && !bad; ++j) {
            if (lengths[j] == 0 || options[j][0] == ' ') continue;
            uint32_t pick = 0;
            while (kind->keys[pick] != '\0' && kind->keys[pick] != options[j][0]) ++pick;
            if (kind->keys[pick] == '\0') {
                bad = 1;
                break;
            }
            const char *item = work_items[work_top + j];
            uint32_t word = 0;
            while (item[word] != '\0' && item[word] != ' ') ++word;
            const char *pattern = kind->commands[pick];
            if (pattern[0] == '@') {
                /* 5 on a library: its objects. */
                work_kind = 1;
                work_filter_length = 0;
                for (uint32_t n = 0; n < word && n + 2U < sizeof(work_filter); ++n)
                    work_filter[work_filter_length++] = item[n];
                work_filter[work_filter_length++] = '/';
                work_top = 0;
                return work_relist(command, capacity);
            }
            char *out = work_queue[work_queue_count];
            if (pattern[0] == '#' || pattern[0] == '!') {
                if (!work_stream_command(pattern[0], item, word, out, sizeof(work_queue[0]))) {
                    bad = 2;
                    break;
                }
                ++work_queue_count;
                continue;
            }
            uint32_t n = 0;
            for (uint32_t p = 0; pattern[p] != '\0' && n + 1U < sizeof(work_queue[0]); ++p) {
                if (pattern[p] != '%') {
                    out[n++] = pattern[p];
                    continue;
                }
                for (uint32_t w = 0; w < word && n + 1U < sizeof(work_queue[0]); ++w) out[n++] = item[w];
            }
            out[n] = '\0';
            ++work_queue_count;
        }
        if (bad == 1) menu_set_note("That option is not valid on this list.");
        if (bad) continue;
        if (work_queue_count == 0) {
            menu_set_note("Type an option number next to an entry, then press Enter.");
            continue;
        }
        menu_copy(command, capacity, work_queue[0]);
        work_queue_next = 1;
        console_write_text("\x1b[2J\x1b[H> ");
        console_write_text(command);
        console_write_text("\n");
        return 1;
    }
}

/* Send a message: returns 1 with an SNDMSG command, 0 if cancelled. */
static int send_message_screen(char *command, uint32_t capacity)
{
    static char values[3][40];
    const uint32_t rows[3] = {6U, 8U, 9U}, cols[3] = {33U, 33U, 33U}, widths[3] = {10U, 40U, 39U};
    uint32_t lengths[3] = {0U, 0U, 0U};
    for (;;) {
        (void)menu_messages_waiting();
        work_heading("SNDMSG", "Send a Message");
        menu_text_at(3U, 2U, "Type choices, press Enter.");
        menu_text_at(6U, 4U, "To user profile or *ALL . :");
        menu_text_at(8U, 4U, "Message text  . . . . . . :");
        if (!tn5250_active()) {
            menu_text_at(6U, 33U, "__________");
            menu_text_at(8U, 33U, "________________________________________");
            menu_text_at(9U, 33U, "_______________________________________");
        }
        menu_text_at(22U, 2U, "F3=Exit   F12=Cancel");
        if (menu_note[0] != '\0') {
            menu_text_at(24U, 2U, menu_note);
            menu_note[0] = '\0';
        }
        int read = work_read(rows, cols, widths, values, lengths, 3U);
        if (read == SCREEN_F3 || read == SCREEN_F12) return 0;
        if (read != SCREEN_ENTER) continue;
        if (lengths[0] == 0 || lengths[1] + lengths[2] == 0) {
            menu_set_note("Type a user profile (or *ALL) and the message text.");
            continue;
        }
        static const char lead[] = "SNDMSG TOUSR(";
        uint32_t n = 0;
        for (uint32_t i = 0; lead[i] != '\0' && n + 1U < capacity; ++i) command[n++] = lead[i];
        for (uint32_t i = 0; i < lengths[0] && n + 1U < capacity; ++i) command[n++] = values[0][i];
        if (n + 2U < capacity) {
            command[n++] = ')';
            command[n++] = ' ';
        }
        for (uint32_t i = 0; i < lengths[1] && n + 1U < capacity; ++i) command[n++] = values[1][i];
        if (lengths[1] != 0 && lengths[2] != 0 && n + 1U < capacity && lengths[1] < 40U)
            command[n++] = ' ';
        for (uint32_t i = 0; i < lengths[2] && n + 1U < capacity; ++i) command[n++] = values[2][i];
        command[n] = '\0';
        lengths[0] = lengths[1] = lengths[2] = 0;
        console_write_text("\x1b[2J\x1b[H> ");
        console_write_text(command);
        console_write_text("\n");
        return 1;
    }
}

/*
 * Work with messages: the queue of the signed-on profile (at most 8). The
 * messages shown are marked read. Returns 1 with a command to run (sending
 * a message, clearing the queue), 0 back to the menu.
 */
static int message_screen(char *command, uint32_t capacity)
{
    static char options[MSGQ_MAX][40];
    uint32_t rows[MSGQ_MAX], cols[MSGQ_MAX], widths[MSGQ_MAX], lengths[MSGQ_MAX];
    uint32_t user = menu_user_id();
    for (;;) {
        if (msgq_load(user) != 0) {
            menu_set_note("Message queue data is invalid.");
            message_count = 0;
        }
        uint32_t count = message_count;
        int unread = 0;
        for (uint32_t i = 0; i < count; ++i)
            if ((messages[i].flags & MSGQ_FLAG_READ) == 0U) unread = 1;
        tn5250_set_message_light(0);
        work_heading("WRKMSG", "Work with Messages");
        menu_text_at(3U, 2U, "Type options, press Enter.");
        menu_text_at(4U, 4U, "4=Remove   5=Display");
        screen_cursor(6U, 2U);
        console_write_text("\x1b[1mOpt  From      Message\x1b[0m");
        for (uint32_t i = 0; i < count; ++i) {
            rows[i] = 7U + i;
            cols[i] = 3U;
            widths[i] = 1U;
            lengths[i] = 0;
            options[i][0] = '\0';
            if (!tn5250_active()) menu_text_at(7U + i, 3U, "_");
            char sender[9];
            for (uint32_t n = 0; n < 8U; ++n) sender[n] = messages[i].sender_name[n];
            sender[8] = '\0';
            menu_text_at(7U + i, 5U, (messages[i].flags & MSGQ_FLAG_READ) == 0U ? "*" : " ");
            menu_text_at(7U + i, 7U, sender[0] != '\0' ? sender : "*RETIRED");
            char text[59];
            uint32_t n = 0;
            while (n + 1U < sizeof(text) && messages[i].text[n] != '\0') {
                text[n] = messages[i].text[n];
                ++n;
            }
            text[n] = '\0';
            menu_text_at(7U + i, 17U, text);
        }
        if (count == 0) menu_text_at(7U, 7U, "(No messages)");
        menu_text_at(17U, 4U, "* = new. Messages shown here are marked as read.");
        menu_text_at(22U, 2U, "F3=Exit   F5=Refresh   F6=Send a message   F11=Remove all   F12=Cancel");
        if (menu_note[0] != '\0') {
            menu_text_at(24U, 2U, menu_note);
            menu_note[0] = '\0';
        }
        if (unread) {
            for (uint32_t i = 0; i < count; ++i) messages[i].flags |= MSGQ_FLAG_READ;
            if (msgq_save(user) != 0) menu_set_note("Could not mark messages as read.");
        }
        int read = work_read(rows, cols, widths, options, lengths, count);
        if (read == SCREEN_F3 || read == SCREEN_F12) {
            work_kind = -1;
            return 0;
        }
        if (read == SCREEN_F5) continue;
        if (read == SCREEN_F6) {
            if (send_message_screen(command, capacity)) return 1;
            continue;
        }
        if (read == SCREEN_F11) {
            menu_copy(command, capacity, "CLRMSGQ");
            console_write_text("\x1b[2J\x1b[H> CLRMSGQ\n");
            return 1;
        }
        if (read != SCREEN_ENTER) continue;
        if (msgq_load(user) != 0) continue;
        int bad = 0, removed = 0, shown_one = 0;
        for (uint32_t i = 0; i < count && i < message_count; ++i) {
            if (lengths[i] == 0 || options[i][0] == ' ') continue;
            if (options[i][0] == '5' && !shown_one) {
                shown_one = 1;
                work_heading("DSPMSG", "Message Details");
                char sender[9];
                for (uint32_t n = 0; n < 8U; ++n) sender[n] = messages[i].sender_name[n];
                sender[8] = '\0';
                menu_text_at(4U, 4U, "From  . . . . :   ");
                console_write_text(sender[0] != '\0' ? sender : "*RETIRED");
                menu_text_at(6U, 4U, "Message . . . :");
                menu_text_at(7U, 4U, messages[i].text);
                menu_text_at(22U, 2U, "Enter=Continue   F12=Cancel");
                (void)work_read(rows, cols, widths, options, lengths, 0U);
            } else if (options[i][0] == '4') {
                messages[i].flags |= 0x80000000U; /* removed below */
                removed = 1;
            } else if (options[i][0] != '5') {
                bad = 1;
            }
        }
        if (removed) {
            uint32_t kept = 0, gone = 0;
            for (uint32_t i = 0; i < message_count; ++i) {
                if ((messages[i].flags & 0x80000000U) != 0U) {
                    ++gone;
                    continue;
                }
                if (kept != i) {
                    volatile uint8_t *to = (volatile uint8_t *)&messages[kept];
                    const uint8_t *from = (const uint8_t *)&messages[i];
                    for (uint32_t b = 0; b < sizeof(messages[0]); ++b) to[b] = from[b];
                }
                ++kept;
            }
            message_count = kept;
            if (msgq_save(user) != 0) menu_set_note("Could not remove the messages.");
            else menu_set_note(gone == 1U ? "1 message removed." : "Messages removed.");
        }
        if (bad) menu_set_note("That option is not valid on this list.");
    }
}

/*
 * Shows the current menu until a command is chosen: returns 1 with it in
 * command, or 0 when F3 leaves the menus.
 */
/*
 * Command prompts (2026-12-08): on the menus' command line, a command name
 * and F4 open a screen with a field for each parameter; Enter puts the
 * command together and runs it. kind 'P' adds the value as it is, 'K'
 * adds KEYWORD(value). Empty fields are left out.
 */
struct prompt_parameter {
    char label[32];
    char keyword[8];
    char kind;
    uint8_t width;
};

struct command_prompt {
    char name[10];
    char title[36];
    uint32_t count;
    struct prompt_parameter parameters[5];
};

static const struct command_prompt command_prompts[] = {
    {"CRTLIB", "Create Library", 1, {{"Library", "", 'P', 10}}},
    {"CRTPF", "Create Physical File", 4, {
        {"File (library/name)", "", 'P', 21},
        {"Fields (name:A10 qty:S5 ...)", "FIELDS", 'K', 39},
        {"Key fields", "KEYFLD", 'K', 30},
        {"Unique keys (*YES, *NO)", "UNIQUE", 'K', 4}}},
    {"CRTLF", "Create Logical File", 4, {
        {"Logical file (library/name)", "", 'P', 21},
        {"Physical file", "PFILE", 'K', 21},
        {"Key fields", "KEYFLD", 'K', 30},
        {"Unique keys (*YES, *NO)", "UNIQUE", 'K', 4}}},
    {"CRTDTAQ", "Create Data Queue", 3, {
        {"Data queue (library/name)", "", 'P', 21},
        {"Entry length", "MAXLEN", 'K', 5},
        {"Key length (keyed queue)", "KEYLEN", 'K', 3}}},
    {"SNDMSG", "Send a Message", 2, {
        {"To user profile or *ALL", "TOUSR", 'K', 10},
        {"Message text", "", 'P', 39}}},
    {"CALL", "Call a Program", 2, {
        {"Program", "", 'P', 10},
        {"Parameters", "PARM", 'K', 39}}},
    {"SBMJOB", "Submit a Job", 2, {
        {"Program, or SCRIPT lib/name", "", 'P', 30},
        {"Time limit in seconds", "TIMLMT", 'K', 4}}},
    {"CRTBNDC", "Compile a C Program", 2, {
        {"Program", "PGM", 'K', 10}, {"Source stream file", "SRCSTMF", 'K', 39}}},
    {"CRTBNDCBL", "Compile a COBOL Program", 3, {
        {"Program", "PGM", 'K', 10}, {"Source stream file", "SRCSTMF", 'K', 39},
        {"Debug checks (*YES, *NO)", "DEBUG", 'K', 4}}},
    {"CRTBNDRPG", "Compile an RPG Program", 2, {
        {"Program", "PGM", 'K', 10}, {"Source stream file", "SRCSTMF", 'K', 39}}},
    {"CRTSQLCBL", "Compile COBOL with SQL", 2, {
        {"Program", "PGM", 'K', 10}, {"Source stream file", "SRCSTMF", 'K', 39}}},
    {"CRTSQLRPG", "Compile RPG with SQL", 2, {
        {"Program", "PGM", 'K', 10}, {"Source stream file", "SRCSTMF", 'K', 39}}},
    {"DSPPFM", "Display a File's Records", 1, {{"File (library/name)", "", 'P', 21}}},
    {"DSPFFD", "Display a File's Fields", 1, {{"File (library/name)", "", 'P', 21}}},
    {"SQL", "Run an SQL Statement", 1, {{"Statement", "", 'P', 39}}},
};

/* The prompt for the first word of `line`, or 0. */
static const struct command_prompt *prompt_find(const char *line, uint32_t length)
{
    uint32_t start = 0;
    while (start < length && line[start] == ' ') ++start;
    uint32_t end = start;
    while (end < length && line[end] != ' ') ++end;
    for (uint32_t i = 0; i < sizeof(command_prompts) / sizeof(command_prompts[0]); ++i) {
        const char *name = command_prompts[i].name;
        uint32_t n = 0;
        while (name[n] != '\0' && start + n < end && menu_upper(line[start + n]) == name[n]) ++n;
        if (name[n] == '\0' && start + n == end) return &command_prompts[i];
    }
    return 0;
}

/* The prompt screen: 1 with the command put together, 0 if cancelled. */
static int prompt_screen(const struct command_prompt *prompt, char *command, uint32_t capacity)
{
    static char values[5][40];
    uint32_t rows[5], cols[5], widths[5], lengths[5];
    for (uint32_t i = 0; i < prompt->count; ++i) {
        rows[i] = 5U + 2U * i;
        cols[i] = 36U;
        widths[i] = prompt->parameters[i].width;
        lengths[i] = 0;
    }
    for (;;) {
        (void)menu_messages_waiting();
        console_write_text("\x1b[2J\x1b[H");
        menu_text_at(1U, 2U, prompt->name);
        uint32_t title_length = 0;
        while (prompt->title[title_length] != '\0') ++title_length;
        screen_cursor(1U, 41U - title_length / 2U);
        console_write_text("\x1b[1m");
        console_write_text(prompt->title);
        console_write_text("\x1b[0m");
        menu_text_at(1U, 63U, "System: OPEN400I");
        menu_text_at(3U, 2U, "Type choices, press Enter.");
        for (uint32_t i = 0; i < prompt->count; ++i) {
            menu_text_at(rows[i], 4U, prompt->parameters[i].label);
            if (!tn5250_active()) {
                screen_cursor(rows[i], cols[i]);
                for (uint32_t n = 0; n < widths[i]; ++n) console_write_bytes("_", 1);
            }
        }
        menu_text_at(22U, 2U, "F3=Exit   F12=Cancel   (HELP ");
        console_write_text(prompt->name);
        console_write_text(" on the command line explains it)");
        if (menu_note[0] != '\0') {
            menu_text_at(24U, 2U, menu_note);
            menu_note[0] = '\0';
        }
        int read = work_read(rows, cols, widths, values, lengths, prompt->count);
        if (read == SCREEN_F3 || read == SCREEN_F12) return 0;
        if (read != SCREEN_ENTER) continue;
        uint32_t n = 0;
        for (uint32_t i = 0; prompt->name[i] != '\0' && n + 1U < capacity; ++i) command[n++] = prompt->name[i];
        for (uint32_t i = 0; i < prompt->count; ++i) {
            if (lengths[i] == 0) continue;
            const struct prompt_parameter *p = &prompt->parameters[i];
            if (n + 1U < capacity) command[n++] = ' ';
            if (p->kind == 'K') {
                for (uint32_t k = 0; p->keyword[k] != '\0' && n + 1U < capacity; ++k) command[n++] = p->keyword[k];
                if (n + 1U < capacity) command[n++] = '(';
            }
            for (uint32_t k = 0; k < lengths[i] && n + 1U < capacity; ++k) command[n++] = values[i][k];
            if (p->kind == 'K' && n + 1U < capacity) command[n++] = ')';
        }
        command[n] = '\0';
        for (uint32_t i = 0; i < prompt->count; ++i) lengths[i] = 0;
        return 1;
    }
}

static int menu_run(char *command, uint32_t capacity)
{
    if (work_capture_on) {
        /* A list command just ran: show its entries. */
        work_capture_on = 0;
        work_parse();
        if (work_screen(command, capacity)) return 1;
        menu_pause = 0;
    } else if (work_kind >= 0) {
        /* Back from a command started on a work-with screen. */
        menu_wait_enter();
        menu_pause = 0;
        if (work_kind != WORK_MESSAGES && work_queue_next < work_queue_count) {
            menu_copy(command, capacity, work_queue[work_queue_next++]);
            console_write_text("\x1b[2J\x1b[H> ");
            console_write_text(command);
            console_write_text("\n");
            return 1;
        }
        if (work_kind == WORK_MESSAGES) {
            if (message_screen(command, capacity)) return 1;
        } else {
            return work_relist(command, capacity);
        }
    }
    if (menu_pause) {
        menu_pause = 0;
        menu_wait_enter();
    }
    for (;;) {
        uint32_t waiting = menu_messages_waiting();
        const struct menu *menu = &menus[menu_stack[menu_depth]];
        console_write_text("\x1b[2J\x1b[H");
        menu_text_at(1U, 2U, menu->name);
        uint32_t title_length = 0;
        while (menu->title[title_length] != '\0') ++title_length;
        screen_cursor(1U, 41U - title_length / 2U);
        console_write_text("\x1b[1m");
        console_write_text(menu->title);
        console_write_text("\x1b[0m");
        menu_text_at(1U, 63U, "System: OPEN400I");
        menu_text_at(3U, 2U, "Select one of the following:");
        for (uint32_t i = 0; i < menu->count; ++i) {
            const struct menu_item *item = &menu->items[i];
            screen_cursor(5U + i + (item->number >= 90U ? 1U : 0U), 6U);
            menu_number(item->number);
            console_write_text(". ");
            console_write_text(item->text);
        }
        menu_text_at(19U, 2U, "Selection or command");
        menu_text_at(20U, 2U, "===>");
        menu_text_at(22U, 2U, "F1=Help   F3=Exit   F4=Prompt   F9=Retrieve   F12=Cancel   Enter=Run");
        if (menu_note[0] != '\0') {
            menu_text_at(24U, 2U, menu_note);
            menu_note[0] = '\0';
        } else if (waiting != 0) {
            menu_text_at(24U, 2U, "New messages are waiting: Messages menu, option 1.");
        }
        int read;
        tn5250_prompt_key(1);
        screen_prompt_key = 1;
        if (tn5250_active()) {
            read = tn5250_read_line(20U, 7U, 73U, menu_line, &menu_line_length);
        } else {
            screen_cursor(20U, 7U);
            console_write_bytes(menu_line, menu_line_length);
            read = screen_read_field(menu_line, 73U, &menu_line_length, 0);
        }
        tn5250_prompt_key(0);
        screen_prompt_key = 0;
        if (read == SCREEN_F1) {
            /* A command name: its HELP; an option number: its command's. */
            uint32_t s = 0, e;
            while (s < menu_line_length && menu_line[s] == ' ') ++s;
            e = s;
            while (e < menu_line_length && menu_line[e] != ' ') ++e;
            const char *word = menu_line + s;
            uint32_t word_length = e - s;
            if (word_length != 0 && word[0] >= '0' && word[0] <= '9') {
                uint32_t number = 0;
                for (uint32_t n = 0; n < word_length && n < 3U; ++n)
                    number = number * 10U + (uint32_t)(word[n] - '0');
                word_length = 0;
                for (uint32_t i = 0; i < menu->count; ++i) {
                    if (menu->items[i].number == number && menu->items[i].kind == MENU_OPEN) {
                        menu = &menus[menu->items[i].target]; /* that menu's help */
                        break;
                    }
                    const struct menu_item *item = &menu->items[i];
                    if (item->number != number) continue;
                    if (item->kind == MENU_WORK) word = work_kinds[item->target].list;
                    else if (item->kind == MENU_PROMPT || item->kind == MENU_RUN) word = item->command;
                    else if (item->kind == MENU_SEND) word = "SNDMSG";
                    else break;
                    while (word[word_length] != '\0' && word[word_length] != ' ') ++word_length;
                }
            }
            if (word_length == 0 || word_length > 20U) {
                menu_line_length = 0;
                menu_help(menu);
                continue;
            }
            char help[32] = "HELP ";
            for (uint32_t n = 0; n < word_length; ++n) help[5U + n] = word[n];
            help[5U + word_length] = '\0';
            menu_copy(command, capacity, help);
            menu_line_length = 0;
            console_write_text("\x1b[2J\x1b[H> ");
            console_write_text(command);
            console_write_text("\n");
            menu_pause = 1;
            return 1;
        }
        if (read == SCREEN_F9) {
            if (menu_recall_count == 0) {
                menu_set_note("No command to retrieve yet: F9 brings back the ones you run here.");
                continue;
            }
            if (menu_recall_back >= menu_recall_count) menu_recall_back = 0; /* from the newest again */
            uint32_t at = (menu_recall_next + MENU_RECALL - 1U - menu_recall_back) % MENU_RECALL;
            ++menu_recall_back;
            uint32_t n = 0;
            while (menu_recall[at][n] != '\0' && n < 73U) {
                menu_line[n] = menu_recall[at][n];
                ++n;
            }
            menu_line_length = n;
            continue;
        }
        if (read == SCREEN_F4) {
            const struct command_prompt *prompt = prompt_find(menu_line, menu_line_length);
            if (prompt == 0) {
                menu_set_note("Type a command name, then F4: CRTPF, CRTLF, CRTDTAQ, CALL, SQL, ...");
                continue;
            }
            if (!prompt_screen(prompt, command, capacity)) continue;
            menu_remember(command);
            menu_line_length = 0;
            console_write_text("\x1b[2J\x1b[H> ");
            console_write_text(command);
            console_write_text("\n");
            menu_pause = 1;
            return 1;
        }
        if (read == SCREEN_F3 || (read == SCREEN_F12 && menu_depth == 0)) {
            menu_active = 0;
            menu_depth = 0;
            menu_line_length = 0;
            console_write_text("\x1b[2J\x1b[H");
            return 0;
        }
        if (read == SCREEN_F12) {
            --menu_depth;
            menu_line_length = 0;
            continue;
        }
        if (read != SCREEN_ENTER) continue;
        uint32_t start = 0;
        while (start < menu_line_length && menu_line[start] == ' ') ++start;
        if (start == menu_line_length) continue;
        uint32_t number = 0, digits = 0;
        while (start + digits < menu_line_length && digits < 3U &&
               menu_line[start + digits] >= '0' && menu_line[start + digits] <= '9') {
            number = number * 10U + (uint32_t)(menu_line[start + digits] - '0');
            ++digits;
        }
        if (digits != 0 && start + digits == menu_line_length) {
            const struct menu_item *chosen = 0;
            for (uint32_t i = 0; i < menu->count; ++i)
                if (menu->items[i].number == number) chosen = &menu->items[i];
            menu_line_length = 0;
            if (chosen == 0) {
                menu_set_note("That selection is not on this menu.");
                continue;
            }
            if (chosen->kind == MENU_WORK) {
                work_kind = (int)chosen->target;
                work_filter_length = 0;
                work_top = 0;
                return work_relist(command, capacity);
            }
            if (chosen->kind == MENU_MESSAGES || chosen->kind == MENU_SEND) {
                work_kind = WORK_MESSAGES;
                int run = chosen->kind == MENU_MESSAGES ? message_screen(command, capacity)
                                                        : send_message_screen(command, capacity);
                if (run && chosen->kind == MENU_SEND) {
                    work_kind = -1;
                    menu_pause = 1;
                }
                if (run) return 1;
                work_kind = -1;
                continue;
            }
            if (chosen->kind == MENU_OPEN) {
                if (menu_depth + 1U < sizeof(menu_stack) / sizeof(menu_stack[0]))
                    menu_stack[++menu_depth] = chosen->target;
                continue;
            }
            uint32_t n = 0;
            while (chosen->command[n] != '\0' && n < 73U) {
                menu_line[n] = chosen->command[n];
                ++n;
            }
            menu_line_length = n;
            if (chosen->kind == MENU_PROMPT) {
                menu_set_note("Complete the command, then press Enter.");
                continue;
            }
            start = 0;
        }
        uint32_t n = 0;
        while (start + n < menu_line_length && n + 1U < capacity) {
            command[n] = menu_line[start + n];
            ++n;
        }
        while (n > 0 && command[n - 1U] == ' ') --n;
        command[n] = '\0';
        menu_remember(command);
        menu_line_length = 0;
        console_write_text("\x1b[2J\x1b[H> ");
        console_write_text(command);
        console_write_text("\n");
        menu_pause = 1;
        return 1;
    }
}

/*
 * The sign-on display of a 5250 session. Its two fields are handed to the
 * console's usual prompts as typed lines, so sign-on rules (disabled
 * profiles, bad-password counts, setting a first password, expired
 * passwords) stay in one place.
 */
static void signon_screen(void)
{
    static char values[2][40];
    const uint32_t rows[2] = {12U, 13U}, cols[2] = {46U, 46U}, widths[2] = {10U, 32U};
    for (;;) {
        uint32_t lengths[2] = {0U, 0U};
        console_write_text("\x1b[2J\x1b[H");
        /* The logo: blocks of reverse color, white to red like the
         * website's chrome-and-fire logo, with a horizon line under it.
         * Gaps are two cells wide, since a 5250 attribute takes a cell. */
        console_write_text(
        "\x1b[2;10H\x1b[47m        \x1b[0m  \x1b[47m      \x1b[0m  \x1b[47m      \x1b[0m  \x1b[47m  \x1b[0m    \x1b[47m  \x1b[0m  \x1b[47m  \x1b[0m  \x1b[47m  \x1b[0m  \x1b[47m      \x1b[0m  \x1b[47m      \x1b[0m  \x1b[47m  \x1b[0m"
        "\x1b[3;10H\x1b[46m  \x1b[0m    \x1b[46m  \x1b[0m  \x1b[46m  \x1b[0m  \x1b[46m  \x1b[0m  \x1b[46m  \x1b[0m      \x1b[46m    \x1b[0m  \x1b[46m  \x1b[0m  \x1b[46m  \x1b[0m  \x1b[46m  \x1b[0m  \x1b[46m  \x1b[0m  \x1b[46m  \x1b[0m  \x1b[46m  \x1b[0m  \x1b[46m  \x1b[0m    "
        "\x1b[4;10H\x1b[44m  \x1b[0m    \x1b[44m  \x1b[0m  \x1b[44m      \x1b[0m  \x1b[44m    \x1b[0m    \x1b[44m  \x1b[0m  \x1b[44m    \x1b[0m  \x1b[44m      \x1b[0m  \x1b[44m  \x1b[0m  \x1b[44m  \x1b[0m  \x1b[44m  \x1b[0m  \x1b[44m  \x1b[0m  \x1b[44m  \x1b[0m"
        "\x1b[5;10H\x1b[45m  \x1b[0m    \x1b[45m  \x1b[0m  \x1b[45m  \x1b[0m      \x1b[45m  \x1b[0m      \x1b[45m  \x1b[0m    \x1b[45m  \x1b[0m      \x1b[45m  \x1b[0m  \x1b[45m  \x1b[0m  \x1b[45m  \x1b[0m  \x1b[45m  \x1b[0m  \x1b[45m  \x1b[0m  \x1b[45m  \x1b[0m"
        "\x1b[6;10H\x1b[41m        \x1b[0m  \x1b[41m  \x1b[0m      \x1b[41m      \x1b[0m  \x1b[41m  \x1b[0m    \x1b[41m  \x1b[0m      \x1b[41m  \x1b[0m  \x1b[41m      \x1b[0m  \x1b[41m      \x1b[0m  \x1b[41m  \x1b[0m");
        console_write_text("\x1b[34m");
        menu_text_at(7U, 10U, "______________________________________________________________");
        console_write_text("\x1b[0m\x1b[36m");
        menu_text_at(8U, 19U, "OPEN400I  -  5250 session  -  version " OPEN400I_VERSION "");
        console_write_text("\x1b[0m");
        screen_cursor(10U, 37U);
        console_write_text("\x1b[1mSign On\x1b[0m");
        menu_text_at(12U, 17U, "User  . . . . . . . . . :");
        menu_text_at(13U, 17U, "Password  . . . . . . . :");
        menu_text_at(15U, 17U, "Profiles:");
        uint32_t count = profile_store_count();
        for (uint32_t i = 0; i < count; ++i) {
            const struct open400i_user_profile *profile = profile_store_get(i);
            char name[12];
            uint32_t n = 0;
            while (n < sizeof(profile->name) && n + 1U < sizeof(name) && profile->name[n] != '\0') {
                name[n] = profile->name[n];
                ++n;
            }
            name[n] = '\0';
            screen_cursor(15U, 27U + 11U * i);
            console_write_text(name);
        }
        menu_text_at(16U, 17U, "A profile without a password chooses one next.");
        menu_text_at(20U, 17U, "Open400i: an independent learning system, not IBM i.");
        console_write_text("\x1b[33m");
        menu_text_at(22U, 3U, "MIT License. Copyright (c) 2026 Mihai-Nicolae Popescu. See About, option 8.");
        console_write_text("\x1b[0m");
        if (signon_displays++ != 0)
            menu_text_at(24U, 2U, "The last sign-on did not complete. Enter the user and password again.");
        tn5250_hide_fields(2U);
        int read = tn5250_read_fields(rows, cols, widths, values, lengths, 2U);
        if (!tn5250_active()) return;
        if (read != 0 || lengths[0] == 0) continue;
        char keys[80];
        uint32_t k = 0;
        for (uint32_t i = 0; i < lengths[0]; ++i) keys[k++] = values[0][i];
        keys[k++] = '\r';
        values[0][lengths[0]] = '\0';
        int found = -1;
        if (lengths[0] == 1U && values[0][0] >= '1' && values[0][0] <= '9' &&
            (uint32_t)(values[0][0] - '1') < count)
            found = values[0][0] - '1';
        else
            found = profile_store_find(values[0]);
        if (found >= 0 && lengths[1] != 0 && profile_store_has_password((uint32_t)found)) {
            for (uint32_t i = 0; i < lengths[1]; ++i) keys[k++] = values[1][i];
            keys[k++] = '\r';
        }
        console_clear_bytes(values[1], sizeof(values[1]));
        tn5250_push_keys(keys, k);
        console_clear_bytes(keys, sizeof(keys));
        console_write_text("\x1b[2J\x1b[H");
        return;
    }
}

/* Is text (length bytes) a whole number: digits with an optional '-'? */
static int screen_number_ok(const char *text, uint32_t length)
{
    uint32_t start = length != 0 && text[0] == '-' ? 1U : 0U;
    if (start == length) return 0;
    for (uint32_t i = start; i < length; ++i)
        if (text[i] < '0' || text[i] > '9') return 0;
    return 1;
}

/*
 * After Enter on a list with SELECT: the first option typed on a row that
 * shows a record goes into the opt variable and that record's first field
 * (its first 32 characters when the file has no fields) into the key
 * variable; with no option typed both become empty. options[k] is the
 * character typed on list row k, or 0. 1, or SCRIPT_ERROR.
 */
static int screen_pick_finish(const char *options)
{
    if (screen_pick_rows == 0) return 1;
    uint32_t first = screen_list_page * screen_pick_rows;
    for (uint32_t k = 0; k < screen_pick_rows; ++k) {
        const uint8_t *record = screen_list_record(first + k);
        char option = options[k];
        if (option == 0 || option == ' ' || option == '_' || record == 0) continue;
        uint32_t offset = 0, length = record_file.rcdlen;
        if (record_file_field_count() != 0) {
            const char *name;
            char type;
            record_file_field(0, &name, &type, &length, &offset);
        }
        if (length > SCRIPT_VAR_VALUE_BYTES) length = SCRIPT_VAR_VALUE_BYTES;
        while (length > 0 && record[offset + length - 1U] == ' ') --length;
        if (script_store_index((uint32_t)screen_pick_opt, &option, 1U) != 1 ||
            script_store_index((uint32_t)screen_pick_key, (const char *)record + offset, length) != 1)
            return SCRIPT_ERROR;
        return 1;
    }
    if (script_store_index((uint32_t)screen_pick_opt, "", 0U) != 1 ||
        script_store_index((uint32_t)screen_pick_key, "", 0U) != 1)
        return SCRIPT_ERROR;
    return 1;
}

/* F7 / F8: moves the list a page if it can and redraws it; 1 if it moved. */
static int screen_page(int key, int list)
{
    if (list < 0) return 0;
    uint32_t rows = screen_length[list];
    if (key == SCREEN_F7) {
        if (screen_list_page == 0) return 0;
        --screen_list_page;
    } else {
        if (screen_list_record((screen_list_page + 1U) * rows) == 0) return 0;
        ++screen_list_page;
    }
    screen_draw_list((uint32_t)list);
    return 1;
}

static void screen_message(const char *text)
{
    screen_cursor(24U, 1U);
    console_write_text("\x1b[2K");
    console_write_text(text);
}

/* SNDRCVF / SNDF DSPF(lib/name) [FKEY(&k)] [MODE(*BLOCK)]: returns 0 or SCRIPT_ERROR. */
static int screen_for_program; /* program_screen: no "Screen ended" line */
static int script_screen(uint32_t user_id, const char *arguments, int read_input)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    int got = script_keyword_value(arguments, "DSPF", name, sizeof(name));
    char mode[10];
    int mode_got = script_keyword_value(arguments, "MODE", mode, sizeof(mode));
    int block = mode_got > 0 && command_equals(mode, "*BLOCK");
    if (got <= 0 || (mode_got != -1 && (!read_input || !block))) {
        console_failure(OPEN400I_MSG_INPUT, read_input
            ? "Usage: SNDRCVF DSPF(lib/name) [FKEY(&var)] [MODE(*BLOCK)]\n"
            : "Usage: SNDF DSPF(lib/name)\n");
        return SCRIPT_ERROR;
    }
    int length = object_store_get_as(user_id, name, (uint32_t)got, screen_source,
                                     sizeof(screen_source));
    if (length < 0) {
        console_failure_result(length, length == -2 ? "Display file not found.\n"
                                                    : "Display file could not be read.\n");
        return SCRIPT_ERROR;
    }
    int count = screen_parse((uint32_t)length);
    if (count < 0) {
        failure_message_id = OPEN400I_MSG_INPUT;
        return SCRIPT_ERROR;
    }
    int list = -1;
    for (uint32_t i = 0; i < (uint32_t)count; ++i)
        if (screen_kind[i] == 'L') list = (int)i;
    screen_list_page = 0;
    if (list >= 0 && !pf_load(user_id, screen_list_file, screen_list_length))
        return SCRIPT_ERROR;
    if (screen_pick_rows != 0 && read_input && !block && !tn5250_active()) {
        console_failure(OPEN400I_MSG_INPUT, "A list with SELECT needs MODE(*BLOCK) on this console.\n");
        return SCRIPT_ERROR;
    }
    console_write_bytes("\x1b[2J", 4);
    for (uint32_t i = 0; i < (uint32_t)count; ++i) screen_draw(i);
    const char *key = "ENTER";
    if (read_input && tn5250_active()) {
        /* A 5250 session: all input fields on one screen, any mode. */
        static char values[SCREEN_MAX_ITEMS][40];
        uint32_t rows[SCREEN_MAX_ITEMS], cols[SCREEN_MAX_ITEMS], widths[SCREEN_MAX_ITEMS];
        uint32_t lengths[SCREEN_MAX_ITEMS], item[SCREEN_MAX_ITEMS];
        uint32_t fields = 0;
        for (uint32_t i = 0; i < (uint32_t)count; ++i) {
            if (screen_kind[i] != 'I' && screen_kind[i] != 'P') continue;
            uint32_t n = 0;
            if (screen_kind[i] == 'I') {
                uint32_t index = (uint32_t)screen_var[i];
                n = script_var_lengths[index] < screen_length[i]
                    ? script_var_lengths[index] : screen_length[i];
            }
            for (uint32_t c = 0; c < n; ++c) values[fields][c] = script_var_values[(uint32_t)screen_var[i]][c];
            rows[fields] = screen_row[i];
            cols[fields] = screen_col[i];
            widths[fields] = screen_length[i];
            lengths[fields] = n;
            item[fields++] = i;
        }
        for (;;) {
            int read = tn5250_read_fields(rows, cols, widths, values, lengths, fields);
            if (read == SCREEN_F3 || read == SCREEN_F12) {
                key = read == SCREEN_F3 ? "F3" : "F12";
                break;
            }
            if (read == SCREEN_F7 || read == SCREEN_F8) {
                (void)screen_page(read, list);
                for (uint32_t f = 0; f < fields; ++f)
                    if (screen_kind[item[f]] == 'P') lengths[f] = 0;
                continue;
            }
            int bad = -1;
            for (uint32_t f = 0; f < fields && bad < 0; ++f)
                if (screen_type[item[f]] == 'S' && lengths[f] != 0 &&
                    !screen_number_ok(values[f], lengths[f])) bad = (int)f;
            if (bad >= 0) {
                screen_message("Value must be a whole number (digits, optional -).");
                continue;
            }
            char options[SCREEN_MAX_ITEMS];
            for (uint32_t k = 0; k < SCREEN_MAX_ITEMS; ++k) options[k] = 0;
            for (uint32_t f = 0; f < fields; ++f) {
                if (screen_kind[item[f]] == 'P') {
                    if (lengths[f] != 0) options[item[f] - screen_pick_first] = values[f][0];
                    continue;
                }
                if (lengths[f] == 0) continue; /* an empty field keeps its value */
                if (script_store_index((uint32_t)screen_var[item[f]], values[f], lengths[f]) != 1) {
                    screen_cursor(24U, 1U);
                    console_write_text("\n");
                    return SCRIPT_ERROR;
                }
            }
            if (screen_pick_finish(options) != 1) return SCRIPT_ERROR;
            break;
        }
        read_input = 2; /* done: skip the console readers below */
    }
    if (read_input == 1 && block) {
        /* Block mode: edit any field, Enter submits them all. */
        static char typed[SCREEN_MAX_ITEMS][40];
        uint32_t typed_length[SCREEN_MAX_ITEMS];
        int current = -1;
        for (uint32_t i = 0; i < (uint32_t)count; ++i) {
            if (screen_kind[i] != 'I' && screen_kind[i] != 'P') continue;
            uint32_t n = 0;
            if (screen_kind[i] == 'I') {
                uint32_t index = (uint32_t)screen_var[i];
                n = script_var_lengths[index] < screen_length[i]
                    ? script_var_lengths[index] : screen_length[i];
                for (uint32_t c = 0; c < n; ++c) typed[i][c] = script_var_values[index][c];
            }
            typed_length[i] = n;
            if (current < 0) current = (int)i;
        }
        while (current >= 0) {
            uint32_t i = (uint32_t)current;
            screen_cursor(screen_row[i], screen_col[i] + typed_length[i]);
            int read = screen_read_field(typed[i], screen_length[i], &typed_length[i], 1);
            if (read == SCREEN_F3 || read == SCREEN_F12) {
                key = read == SCREEN_F3 ? "F3" : "F12";
                break;
            }
            if (read == SCREEN_F7 || read == SCREEN_F8) {
                (void)screen_page(read, list);
                for (uint32_t f = 0; f < (uint32_t)count; ++f)
                    if (screen_kind[f] == 'P') typed_length[f] = 0;
                continue;
            }
            if (read == SCREEN_NEXT || read == SCREEN_PREV) {
                uint32_t step = read == SCREEN_NEXT ? 1U : (uint32_t)count - 1U;
                uint32_t next = i;
                do next = (next + step) % (uint32_t)count;
                while (screen_kind[next] != 'I' && screen_kind[next] != 'P');
                current = (int)next;
                continue;
            }
            /* Enter: every number field must hold a number. */
            int bad = -1;
            for (uint32_t f = 0; f < (uint32_t)count && bad < 0; ++f)
                if (screen_kind[f] == 'I' && screen_type[f] == 'S' &&
                    !screen_number_ok(typed[f], typed_length[f])) bad = (int)f;
            if (bad >= 0) {
                screen_message("Value must be a whole number (digits, optional -).");
                current = bad;
                continue;
            }
            char options[SCREEN_MAX_ITEMS];
            for (uint32_t k = 0; k < SCREEN_MAX_ITEMS; ++k) options[k] = 0;
            for (uint32_t f = 0; f < (uint32_t)count; ++f) {
                if (screen_kind[f] == 'P') {
                    if (typed_length[f] != 0) options[f - screen_pick_first] = typed[f][0];
                    continue;
                }
                if (screen_kind[f] != 'I') continue;
                if (script_store_index((uint32_t)screen_var[f], typed[f], typed_length[f]) != 1) {
                    screen_cursor(24U, 1U);
                    console_write_text("\n");
                    return SCRIPT_ERROR;
                }
            }
            if (screen_pick_finish(options) != 1) return SCRIPT_ERROR;
            break;
        }
    }
    for (uint32_t i = 0; read_input == 1 && !block && i < (uint32_t)count; ++i) {
        if (screen_kind[i] != 'I') continue;
        char typed[40];
        uint32_t typed_length = 0;
        int read;
        for (;;) {
            screen_cursor(screen_row[i], screen_col[i]);
            typed_length = 0;
            read = screen_read_field(typed, screen_length[i], &typed_length, 0);
            if (read == SCREEN_F7 || read == SCREEN_F8 || read == SCREEN_NEXT ||
                read == SCREEN_PREV) {
                if (read == SCREEN_F7 || read == SCREEN_F8) (void)screen_page(read, list);
                screen_draw(i);
                continue;
            }
            if (read != SCREEN_ENTER || typed_length == 0 || screen_type[i] != 'S' ||
                screen_number_ok(typed, typed_length)) break;
            screen_message("Value must be a whole number (digits, optional -).");
        }
        if (read == SCREEN_F3 || read == SCREEN_F12) {
            key = read == SCREEN_F3 ? "F3" : "F12";
            break;
        }
        if (typed_length == 0) continue; /* the shown value stays */
        if (script_store_index((uint32_t)screen_var[i], typed, typed_length) != 1) {
            screen_cursor(24U, 1U);
            console_write_text("\n");
            return SCRIPT_ERROR;
        }
    }
    screen_cursor(24U, 1U);
    console_write_text("\x1b[2K\n");
    if (read_input && screen_for_program) {
        uint32_t key_length = 0;
        while (key[key_length] != '\0') ++key_length;
        if (script_store_keyword(arguments, "FKEY", key, key_length) < 0) return SCRIPT_ERROR;
    } else if (read_input) {
        console_write_text("Screen ended with ");
        console_write_text(key);
        console_write_text(".\n");
        uint32_t key_length = 0;
        while (key[key_length] != '\0') ++key_length;
        if (script_store_keyword(arguments, "FKEY", key, key_length) < 0) return SCRIPT_ERROR;
    }
    return 0;
}

/*
 * MI call 32 (2026-12-09): a program shows a display file. The script
 * variables are set aside, the program's "NAME=value" lines become *CHAR
 * variables of 32 characters, SNDRCVF runs (MODE(*BLOCK) on a console), and
 * the values go back as lines. Returns the key (0, 3 or 12) plus the new
 * length << 16, or a negative errno: -22 for malformed lines or a display
 * file that names an unknown field (its message is shown), -2 no such
 * display file, -13 not authorized, -90 no room for the answer.
 */
static char saved_var_names[SCRIPT_VAR_MAX][SCRIPT_VAR_NAME_BYTES];
static char saved_var_values[SCRIPT_VAR_MAX][SCRIPT_VAR_VALUE_BYTES];
static uint32_t saved_var_lengths[SCRIPT_VAR_MAX], saved_var_limits[SCRIPT_VAR_MAX];
static uint8_t saved_var_decimal[SCRIPT_VAR_MAX], saved_var_scale[SCRIPT_VAR_MAX];
static uint32_t saved_var_count;

static void script_vars_swap(int save)
{
    for (uint32_t i = 0; i < SCRIPT_VAR_MAX; ++i) {
        for (uint32_t n = 0; n < SCRIPT_VAR_NAME_BYTES; ++n) {
            if (save) saved_var_names[i][n] = script_var_names[i][n];
            else script_var_names[i][n] = saved_var_names[i][n];
        }
        for (uint32_t n = 0; n < SCRIPT_VAR_VALUE_BYTES; ++n) {
            if (save) saved_var_values[i][n] = script_var_values[i][n];
            else script_var_values[i][n] = saved_var_values[i][n];
        }
        if (save) {
            saved_var_lengths[i] = script_var_lengths[i];
            saved_var_limits[i] = script_var_limits[i];
            saved_var_decimal[i] = script_var_decimal[i];
            saved_var_scale[i] = script_var_scale[i];
        } else {
            script_var_lengths[i] = saved_var_lengths[i];
            script_var_limits[i] = saved_var_limits[i];
            script_var_decimal[i] = saved_var_decimal[i];
            script_var_scale[i] = saved_var_scale[i];
        }
    }
    if (save) saved_var_count = script_var_count;
    else script_var_count = saved_var_count;
}

int program_screen(uint32_t user_id, const char *name, uint32_t name_length,
                   char *fields, uint32_t length, uint32_t capacity)
{
    script_vars_swap(1);
    script_var_count = 0;
    int result = 0;
    /* The key variable comes first; program names may not start with Q_. */
    static const char key_name[] = "Q_FKEY";
    for (uint32_t n = 0; n < SCRIPT_VAR_NAME_BYTES; ++n)
        script_var_names[0][n] = n < sizeof(key_name) ? key_name[n] : '\0';
    script_var_limits[0] = 5;
    script_var_decimal[0] = 0;
    script_var_scale[0] = 0;
    script_var_values[0][0] = '\0';
    script_var_lengths[0] = 0;
    script_var_count = 1;
    uint32_t i = 0;
    while (i < length && result == 0) {
        uint32_t start = i;
        while (i < length && fields[i] != '\n') ++i;
        uint32_t end = i++;
        if (end == start) continue;
        uint32_t eq = start;
        while (eq < end && fields[eq] != '=') ++eq;
        uint32_t name_bytes = eq - start;
        if (eq == end || name_bytes == 0 || name_bytes >= SCRIPT_VAR_NAME_BYTES ||
            end - eq - 1U > 32U || script_var_count >= SCRIPT_VAR_MAX ||
            (name_bytes >= 2U && script_upper(fields[start]) == 'Q' && fields[start + 1U] == '_')) {
            result = -22;
            break;
        }
        for (uint32_t n = 0; n < name_bytes; ++n) {
            char c = script_upper(fields[start + n]);
            if (!script_var_name_byte(c, n == 0)) result = -22;
        }
        if (result != 0 || script_var_find(fields + start, name_bytes) >= 0) {
            result = -22;
            break;
        }
        uint32_t index = script_var_count++;
        for (uint32_t n = 0; n < SCRIPT_VAR_NAME_BYTES; ++n)
            script_var_names[index][n] = n < name_bytes ? script_upper(fields[start + n]) : '\0';
        script_var_limits[index] = 32;
        script_var_decimal[index] = 0;
        script_var_scale[index] = 0;
        uint32_t value_length = end - eq - 1U;
        for (uint32_t n = 0; n < value_length; ++n) script_var_values[index][n] = fields[eq + 1U + n];
        script_var_values[index][value_length] = '\0';
        script_var_lengths[index] = value_length;
    }
    if (result == -22)
        console_write_text("Screen values are NAME=value lines: names of 1-10 letters, digits or _\n"
                           "  (not Q_...), each once, values of at most 32 characters, 15 names.\n");
    if (result == 0) {
        static char arguments[OPEN400I_OBJECT_NAME_BYTES + 40U];
        uint32_t n = 0;
        static const char head[] = "DSPF(";
        static const char tail[] = ") FKEY(&Q_FKEY) MODE(*BLOCK)";
        for (uint32_t k = 0; head[k] != '\0'; ++k) arguments[n++] = head[k];
        for (uint32_t k = 0; k < name_length; ++k) arguments[n++] = name[k];
        for (uint32_t k = 0; tail[k] != '\0'; ++k) arguments[n++] = tail[k];
        arguments[n] = '\0';
        int length_before = object_store_get_as(user_id, name, name_length, screen_source,
                                                sizeof(screen_source));
        if (length_before < 0) {
            result = length_before;
        } else {
            screen_for_program = 1;
            int shown = script_screen(user_id, arguments, 1);
            screen_for_program = 0;
            if (shown != 0) result = -22;
        }
    }
    if (result == 0) {
        uint32_t out = 0;
        for (uint32_t v = 1; v < script_var_count && result == 0; ++v) {
            uint32_t name_bytes = 0;
            while (name_bytes < SCRIPT_VAR_NAME_BYTES && script_var_names[v][name_bytes] != '\0')
                ++name_bytes;
            if (out + name_bytes + 2U + script_var_lengths[v] > capacity) {
                result = -90;
                break;
            }
            for (uint32_t n = 0; n < name_bytes; ++n) fields[out++] = script_var_names[v][n];
            fields[out++] = '=';
            for (uint32_t n = 0; n < script_var_lengths[v]; ++n) fields[out++] = script_var_values[v][n];
            fields[out++] = '\n';
        }
        if (result == 0) {
            int key = command_equals(script_var_values[0], "F3") ? 3
                    : command_equals(script_var_values[0], "F12") ? 12 : 0;
            result = key | (int)(out << 16);
        }
    }
    script_vars_swap(0);
    return result;
}

/*
 * Record files: the format and the shared logic are in kernel/record_file.c
 * (also used by the MI syscalls). These names keep the console and script
 * commands below readable; they act on the one loaded file, record_file.
 */
#define PF_MAX_RCDLEN OPEN400I_RECORD_MAX_LENGTH
#define pf_rcdlen (record_file.rcdlen)
#define pf_slots (record_file.slots)
#define pf_keylen (record_file.keylen)
#define pf_capacity record_file_capacity
#define pf_slot record_file_slot
#define pf_key_compare record_file_key_compare
#define pf_find_key record_file_find_key

/* Loads a file into record_file. Returns 1, or 0 after printing why. */
static int pf_load(uint32_t user_id, const char *name, uint32_t length)
{
    int result = record_file_load_as(user_id, name, length);
    if (result == 0) return 1;
    if (result == -2) console_failure(OPEN400I_MSG_NOTFOUND, "File not found.\n");
    else if (result == -74) console_failure(OPEN400I_MSG_DAMAGED, "Not a record file, or the file is damaged.\n");
    else console_failure_result(result, "File read failed or access denied.\n");
    return 0;
}

static int pf_save(uint32_t user_id, const char *name, uint32_t length)
{
    if (record_file_save_as(user_id, name, length) == 0) return 1;
    console_failure(OPEN400I_MSG_AUTH, "File update failed (no authority or storage error).\n");
    return 0;
}

/* Copies text into a slot, padded with blanks; 0 after printing if too long. */
static int pf_fill(uint8_t *slot, const char *text)
{
    uint32_t n = 0;
    while (text[n] != '\0') {
        if (n == pf_rcdlen) {
            console_failure(OPEN400I_MSG_TOOLONG, "Record is longer than RCDLEN(");
            console_write_u32(pf_rcdlen);
            console_write_text(").\n");
            return 0;
        }
        slot[1U + n] = (uint8_t)text[n];
        ++n;
    }
    for (; n < pf_rcdlen; ++n) slot[1U + n] = ' ';
    slot[0] = 1U;
    return 1;
}

/* Prints which numeric field of a filled slot is not a number; 1 if all are. */
static int pf_check_numbers(const uint8_t *slot)
{
    uint32_t bad = record_file_check_fields(slot);
    if (bad == 0) return 1;
    const char *field_name = 0;
    char type = 0;
    uint32_t length = 0, offset = 0;
    record_file_field(bad - 1U, &field_name, &type, &length, &offset);
    uint32_t used = 0;
    while (used < 10U && field_name[used] != ' ') ++used;
    console_write_text("Field ");
    console_write_bytes(field_name, used);
    if (type == 'L')
        console_failure(OPEN400I_MSG_INPUT, " must be a date: YYYY-MM-DD.\n");
    else if (type == 'T')
        console_failure(OPEN400I_MSG_INPUT, " must be a time: HH:MM:SS.\n");
    else if (type == 'Z')
        console_failure(OPEN400I_MSG_INPUT, " must be a timestamp: YYYY-MM-DD-HH.MM.SS.\n");
    else
        console_failure(OPEN400I_MSG_INPUT, " must be a number: digits, optionally starting with -.\n");
    return 0;
}

/*
 * VALUES(v1 v2 ...) for ADDRCD/CHGRCD on a file with fields: one value per
 * field, in order; quotes allow blanks ('' is a quote). Text fields are
 * left-aligned and blank-padded; numbers are right-aligned with leading
 * zeros (and '-' first when negative). Fills slot; 1, or 0 after printing
 * why. *matched says whether the text was a VALUES() list at all.
 */
static int pf_decimal_input(char *value, uint32_t *used, uint32_t places);

static int pf_values(uint8_t *slot, const char *text, int *matched)
{
    static const char keyword[] = "VALUES(";
    *matched = 0;
    for (uint32_t i = 0; i < 7U; ++i) {
        char c = text[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (c != keyword[i]) return 0;
    }
    *matched = 1;
    uint32_t count = record_file_field_count();
    if (count == 0) {
        console_failure(OPEN400I_MSG_INPUT, "VALUES() needs a file with fields (CRTPF ... FIELDS()).\n");
        return 0;
    }
    const char *p = text + 7;
    char value[OPEN400I_RECORD_MAX_LENGTH + 1U];
    uint32_t index = 0;
    for (;;) {
        while (*p == ' ') ++p;
        if (*p == ')') { ++p; break; }
        if (*p == '\0' || index == count) { index = count + 1U; break; }
        uint32_t used = 0;
        int bad = 0;
        if (*p == '\'') {
            ++p;
            for (;;) {
                if (*p == '\0') { bad = 1; break; }
                if (*p == '\'') {
                    if (p[1] != '\'') { ++p; break; }
                    ++p;
                }
                if (used < OPEN400I_RECORD_MAX_LENGTH) value[used] = *p;
                ++used;
                ++p;
            }
        } else {
            while (*p != '\0' && *p != ' ' && *p != ')') {
                if (used < OPEN400I_RECORD_MAX_LENGTH) value[used] = *p;
                ++used;
                ++p;
            }
        }
        if (bad) { index = count + 1U; break; }
        const char *field_name = 0;
        char type = 0;
        uint32_t length = 0, offset = 0;
        record_file_field(index, &field_name, &type, &length, &offset);
        uint8_t *target = slot + 1U + offset;
        if ((type == 'L' || type == 'T' || type == 'Z') && used == 8U &&
            script_upper(value[0]) == '*' &&
            script_upper(value[1]) == 'C' && script_upper(value[2]) == 'U' &&
            script_upper(value[3]) == 'R' && script_upper(value[4]) == 'R' &&
            script_upper(value[5]) == 'E' && script_upper(value[6]) == 'N' &&
            script_upper(value[7]) == 'T') {
            /* *CURRENT: today's date or the time from the firmware clock (UTC). */
            struct clock_time now;
            char date_text[10], time_text[8];
            if (!clock_read(&now)) {
                console_failure(OPEN400I_MSG_FAILED, "Clock not available.\n");
                return 0;
            }
            clock_format(&now, date_text, time_text);
            used = type == 'L' ? 10U : type == 'T' ? 8U : 19U;
            for (uint32_t n = 0; n < 10U && type != 'T'; ++n) value[n] = date_text[n];
            for (uint32_t n = 0; n < 8U && type == 'T'; ++n) value[n] = time_text[n];
            if (type == 'Z') {
                value[10] = '-';
                for (uint32_t n = 0; n < 8U; ++n)
                    value[11U + n] = n == 2U || n == 5U ? '.' : time_text[n];
            }
        }
        int fits = used <= length;
        if (type == 'S' && !pf_decimal_input(value, &used, record_file_field_places(index))) {
            uint32_t name_used = 0;
            while (name_used < 10U && field_name[name_used] != ' ') ++name_used;
            console_write_text("Value for ");
            console_write_bytes(field_name, name_used);
            console_failure(OPEN400I_MSG_INPUT, " has more decimal places than the field.\n");
            return 0;
        }
        if (type == 'S') {
            /* Digits with an optional sign; right-aligned, zero-filled. */
            uint32_t start = used != 0 && (value[0] == '-' || value[0] == '+') ? 1U : 0U;
            int negative = start == 1U && value[0] == '-';
            int digits_ok = used > start;
            for (uint32_t n = start; n < used && n < OPEN400I_RECORD_MAX_LENGTH; ++n)
                if (value[n] < '0' || value[n] > '9') digits_ok = 0;
            uint32_t first = start;
            while (first + 1U < used && value[first] == '0') ++first;
            uint32_t digits = used - first;
            fits = digits_ok && digits + (negative ? 1U : 0U) <= length;
            if (!digits_ok) {
                uint32_t name_used = 0;
                while (name_used < 10U && field_name[name_used] != ' ') ++name_used;
                console_write_text("Value for ");
                console_write_bytes(field_name, name_used);
                console_failure(OPEN400I_MSG_INPUT, " is not a whole number.\n");
                return 0;
            }
            if (fits) {
                for (uint32_t n = 0; n < length; ++n) target[n] = '0';
                for (uint32_t n = 0; n < digits; ++n)
                    target[length - digits + n] = (uint8_t)value[first + n];
                if (negative) target[0] = '-';
            }
        } else if (fits) {
            for (uint32_t n = 0; n < length; ++n)
                target[n] = n < used ? (uint8_t)value[n] : (uint8_t)' ';
        }
        if (!fits) {
            uint32_t name_used = 0;
            while (name_used < 10U && field_name[name_used] != ' ') ++name_used;
            console_write_text("Value for ");
            console_write_bytes(field_name, name_used);
            console_failure(OPEN400I_MSG_TOOLONG, " does not fit in ");
            console_write_u32(length);
            console_write_text(" positions.\n");
            return 0;
        }
        ++index;
    }
    while (*p == ' ') ++p;
    if (index != count || *p != '\0') {
        console_failure(OPEN400I_MSG_INPUT, "VALUES() needs one value per field (");
        console_write_u32(count);
        console_write_text("), in order.\n");
        return 0;
    }
    slot[0] = 1U;
    return 1;
}

/* Fills a slot from ADDRCD/CHGRCD text: VALUES(...) or the raw record. */
static int pf_fill_record(uint8_t *slot, const char *text)
{
    int matched = 0;
    /* VALUES() checks numbers itself; dates are checked here (2026-12-06). */
    if (pf_values(slot, text, &matched)) return pf_check_numbers(slot);
    if (matched) return 0;
    return pf_fill(slot, text) && pf_check_numbers(slot);
}

/*
 * KEYFLD(a b *DESCEND c): up to 8 field names, each optionally followed by
 * *DESCEND. Fills names (10 bytes each, uppercase, blank-padded) and
 * descending[]; returns the count, 0 if the list is empty or malformed.
 */
static uint32_t pf_parse_key_list(const char *list, char names[80], uint8_t descending[8])
{
    uint32_t count = 0;
    const char *p = list;
    for (;;) {
        while (*p == ' ') ++p;
        if (*p == '\0') break;
        char word[12];
        uint32_t used = 0;
        while (*p != ' ' && *p != '\0') {
            if (used >= 10U) return 0;
            word[used++] = script_upper(*p++);
        }
        if (used == 8U && word[0] == '*' && word[1] == 'D' && word[2] == 'E' &&
            word[3] == 'S' && word[4] == 'C' && word[5] == 'E' && word[6] == 'N' &&
            word[7] == 'D') {
            if (count == 0 || descending[count - 1U]) return 0;
            descending[count - 1U] = 1;
            continue;
        }
        if (word[0] == '*' || count == OPEN400I_RECORD_MAX_KEYS) return 0;
        for (uint32_t n = 0; n < 10U; ++n) names[count * 10U + n] = n < used ? word[n] : ' ';
        descending[count++] = 0;
    }
    return count;
}

/* UNIQUE(*YES|*NO): 1, 0, `otherwise` when absent, -1 when malformed. */
static int pf_parse_unique(const char *arguments, int otherwise)
{
    char raw[8];
    int got = script_keyword_value(arguments, "UNIQUE", raw, sizeof(raw));
    if (got == -1) return otherwise;
    if (got == 4 && raw[0] == '*' && script_upper(raw[1]) == 'Y' &&
        script_upper(raw[2]) == 'E' && script_upper(raw[3]) == 'S') return 1;
    if (got == 3 && raw[0] == '*' && script_upper(raw[1]) == 'N' &&
        script_upper(raw[2]) == 'O') return 0;
    return -1;
}

/*
 * CRTPF ... FIELDS(name:Tn ...) [KEYFLD(name ...)] [UNIQUE(*YES|*NO)]:
 * parses the definitions; returns the field count (0 after printing why).
 * The key: either *key_fields leading fields (an O4PF0003 file: KEYFLD
 * names the first field only and the key stays unique), or, when *keyed
 * is set, codes[0 .. *key_count) (field index, + 0x80 descending) for an
 * O4PF0004 file, unique when *unique is set.
 */
/* Decimal places of the fields pf_parse_fields() read last. */
static uint8_t pf_new_places[8];

static uint32_t pf_parse_fields(const char *arguments, char names[80], char types[8],
                                uint8_t lengths[8], uint32_t *key_fields,
                                uint8_t codes[8], uint32_t *key_count, int *unique,
                                int *keyed)
{
    static const char usage[] =
        "Usage: CRTPF library/file FIELDS(name:An|Sn|Sn.p|L|T|Z ...) [KEYFLD(name [*DESCEND] ...)] [UNIQUE(*YES|*NO)]: up to 8 fields, A 1-128, S 1-9 digits (.p of them after the decimal point), L a date, T a time, Z a timestamp, 128 in all; up to 8 key fields\n";
    char raw[176];
    int got = script_keyword_value(arguments, "FIELDS", raw, sizeof(raw));
    if (got <= 0) {
        console_write_text(usage);
        return 0;
    }
    uint32_t count = 0;
    const char *p = raw;
    int bad = 0;
    for (uint32_t i = 0; i < 8U; ++i) pf_new_places[i] = 0;
    for (;;) {
        while (*p == ' ') ++p;
        if (*p == '\0') break;
        if (count == OPEN400I_RECORD_MAX_FIELDS) { bad = 1; break; }
        uint32_t used = 0;
        while (*p != ':' && *p != ' ' && *p != '\0') {
            char c = *p++;
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if (used < 10U) names[count * 10U + used] = c;
            ++used;
        }
        if (used == 0 || used > 10U || *p != ':') { bad = 1; break; }
        for (uint32_t n = used; n < 10U; ++n) names[count * 10U + n] = ' ';
        ++p;
        char type = *p == 'a' ? 'A' : *p == 's' ? 'S' : *p == 'l' ? 'L' : *p == 't' ? 'T' :
                    *p == 'z' ? 'Z' : *p;
        ++p;
        uint32_t length = 0, digits = 0;
        while (*p >= '0' && *p <= '9' && digits < 4U) {
            length = length * 10U + (uint32_t)(*p++ - '0');
            ++digits;
        }
        if (type == 'L' && digits == 0) { length = 10U; digits = 1U; } /* a date */
        if (type == 'T' && digits == 0) { length = 8U; digits = 1U; }  /* a time */
        if (type == 'Z' && digits == 0) { length = 19U; digits = 1U; } /* a timestamp */
        uint32_t places = 0;
        if (type == 'S' && digits != 0 && *p == '.') {
            /* Sn.p (2026-12-10): p of the n digits are decimal places. */
            ++p;
            if (*p < '0' || *p > '9' || (p[1] >= '0' && p[1] <= '9')) { bad = 1; break; }
            places = (uint32_t)(*p++ - '0');
            if (places > length) { bad = 1; break; }
        }
        if (digits == 0 || (*p != ' ' && *p != '\0') || length > 255U) { bad = 1; break; }
        types[count] = type;
        lengths[count] = (uint8_t)length;
        pf_new_places[count] = (uint8_t)places;
        ++count;
    }
    *key_fields = 0;
    *key_count = 0;
    *keyed = 0;
    *unique = pf_parse_unique(arguments, 1);
    char key[100];
    int key_got = script_keyword_value(arguments, "KEYFLD", key, sizeof(key));
    if (!bad && key_got > 0) {
        static char key_names[80];
        uint8_t descending[8];
        uint32_t keys = pf_parse_key_list(key, key_names, descending);
        if (keys == 0) bad = 1;
        for (uint32_t k = 0; !bad && k < keys; ++k) {
            int found = -1;
            for (uint32_t i = 0; i < count && found < 0; ++i) {
                uint32_t n = 0;
                while (n < 10U && names[i * 10U + n] == key_names[k * 10U + n]) ++n;
                if (n == 10U) found = (int)i;
            }
            for (uint32_t j = 0; found >= 0 && j < k; ++j)
                if ((codes[j] & 0x7FU) == (uint32_t)found) found = -1; /* named twice */
            if (found < 0) bad = 1;
            else codes[k] = (uint8_t)((uint32_t)found | (descending[k] ? 0x80U : 0U));
        }
        if (!bad) {
            *key_count = keys;
            if (keys == 1U && codes[0] == 0U && *unique == 1) *key_fields = 1;
            else *keyed = 1;
        }
    } else if (key_got != -1) {
        bad = 1;
    }
    if (*unique < 0 || (*key_count == 0 && script_keyword_value(arguments, "UNIQUE", key, sizeof(key)) != -1))
        bad = 1;
    char other[8];
    if (bad || script_keyword_value(arguments, "RCDLEN", other, sizeof(other)) != -1 ||
        script_keyword_value(arguments, "KEYLEN", other, sizeof(other)) != -1 ||
        !record_file_fields_ok(count, names, types, lengths, *key_fields)) {
        console_write_text(usage);
        return 0;
    }
    return count;
}

/*
 * A typed number for an S field with `places` decimal places, such as
 * "-12.5" for 2 places, rewritten in place as its digits ("-1250"). 1, or 0
 * when it has more decimal places than the field (2026-12-10). Text that is
 * no number is left for the caller's check.
 */
static int pf_decimal_input(char *value, uint32_t *used, uint32_t places)
{
    uint32_t point = *used;
    for (uint32_t n = 0; n < *used; ++n)
        if (value[n] == '.') point = n;
    if (places == 0 || point == *used) {
        /* No point: whole units, so places zeros follow. */
        if (places == 0 || *used == 0) return 1;
        for (uint32_t k = 0; k < places && *used < OPEN400I_RECORD_MAX_LENGTH; ++k) value[(*used)++] = '0';
        return 1;
    }
    uint32_t fraction = *used - point - 1U;
    if (fraction > places) return 0;
    for (uint32_t n = point; n + 1U < *used; ++n) value[n] = value[n + 1U];
    --*used;
    for (uint32_t k = fraction; k < places && *used < OPEN400I_RECORD_MAX_LENGTH; ++k) value[(*used)++] = '0';
    if (*used == 1U && value[0] == '-') value[(*used)++] = '0';
    return 1;
}

/* An S field's digits as text: no leading zeros, a decimal point before the
 * last `places` digits ("-0012.50"); its length. */
static uint32_t pf_decimal_text(const uint8_t *data, uint32_t length, uint32_t places, char *out)
{
    uint32_t n = 0, at = 0;
    int negative = length != 0 && data[0] == '-';
    if (negative) at = 1;
    while (at < length && data[at] == '0' && length - at > places + 1U) ++at;
    int zero = 1;
    for (uint32_t k = at; k < length; ++k) if (data[k] != '0') zero = 0;
    if (negative && !zero) out[n++] = '-';
    uint32_t digits = length - at;
    if (digits <= places) {
        out[n++] = '0';
        if (places != 0) out[n++] = '.';
        for (uint32_t k = digits; k < places; ++k) out[n++] = '0';
        while (at < length) out[n++] = (char)data[at++];
        return n;
    }
    for (uint32_t k = 0; at < length; ++k) {
        if (places != 0 && k == digits - places) out[n++] = '.';
        out[n++] = (char)data[at++];
    }
    return n;
}

/* Parses an RRN token; prints why and returns 0 if it names no live record. */
static uint32_t pf_rrn(const char **cursor)
{
    char number[12];
    uint32_t rrn = 0;
    if (command_next_token(cursor, number, sizeof(number)) == 0 ||
        !parse_job_id(number, &rrn) || rrn == 0) {
        console_failure(OPEN400I_MSG_INPUT, "Give the relative record number (1 or more).\n");
        return 0;
    }
    if (rrn > pf_slots || pf_slot(rrn)[0] != 1U) {
        console_write_text("Record ");
        console_write_u32(rrn);
        console_failure(OPEN400I_MSG_NODATA, " not found.\n");
        return 0;
    }
    return rrn;
}

/*
 * Data-queue console messages for a failed kernel/data_queue.c call; the
 * queue functions say nothing themselves.
 */
static void dq_report(int result)
{
    if (data_queue_failed_saving())
        console_failure(OPEN400I_MSG_AUTH, "Data queue update failed (no authority or storage error).\n");
    else if (result == -2)
        console_failure(OPEN400I_MSG_NOTFOUND, "Data queue not found.\n");
    else if (result == -74)
        console_failure(OPEN400I_MSG_DAMAGED, "Not a data queue, or the queue is damaged.\n");
    else if (result == -90) {
        console_failure(OPEN400I_MSG_TOOLONG, "Entry is longer than MAXLEN(");
        console_write_u32(data_queue_maxlen());
        console_write_text(").\n");
    } else if (result == -28)
        console_failure(OPEN400I_MSG_FULL, "Data queue is full.\n");
    else if (result == -11)
        console_failure(OPEN400I_MSG_NODATA, "Data queue is empty.\n");
    else if (result == -75)
        console_failure(OPEN400I_MSG_TOOLONG, "Value is longer than the variable.\n");
    else if (result == -61)
        console_failure(OPEN400I_MSG_NODATA, "No entry with a matching key.\n");
    else if (result == -22)
        console_failure(OPEN400I_MSG_INPUT, "KEY() needs a keyed queue and at most KEYLEN characters.\n");
    else
        console_failure_result(result, "Data queue read failed or access denied.\n");
}

/*
 * Data-queue commands (see kernel/data_queue.c). `which`: 0 CRTDTAQ
 * lib/name MAXLEN(n), 1 SNDDTAQ lib/name text, 2 DSPDTAQ lib/name,
 * 3 CLRDTAQ lib/name. CRTDTAQ takes KEYLEN(1-32) for a keyed queue, whose
 * keys are the first KEYLEN characters of each entry. Unlike IBM i data
 * queues there is no waiting (an empty queue is an error), no LIFO order,
 * no separate key value, and no sender data.
 */
static void command_data_queue(uint32_t user_id, const char *arguments, int which)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    const char *cursor = arguments;
    uint32_t length = command_object_name(&cursor, name);
    if (length == 0) return;
    while (*cursor == ' ') ++cursor;
    int result;
    if (which == 0) {
        char raw[8];
        int32_t maxlen = 0;
        int32_t keylen = 0;
        int got_key = script_keyword_value(cursor, "KEYLEN", raw, sizeof(raw));
        int key_ok = got_key == -1 ||
            (got_key > 0 && script_parse_integer(raw, &keylen) && keylen >= 1 &&
             keylen <= (int32_t)OPEN400I_DATA_QUEUE_MAX_KEY);
        if (script_keyword_value(cursor, "MAXLEN", raw, sizeof(raw)) <= 0 ||
            !script_parse_integer(raw, &maxlen) || maxlen < 1 ||
            maxlen > (int32_t)OPEN400I_DATA_QUEUE_MAX_ENTRY || !key_ok ||
            keylen > maxlen) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: CRTDTAQ library/name MAXLEN(1-128) [KEYLEN(1-32, at most MAXLEN)]\n");
            return;
        }
        uint32_t slash = 0;
        while (name[slash] != '/') ++slash;
        uint32_t owner = 0;
        if (!library_exists_for_user(user_id, name, slash)) {
            console_failure(OPEN400I_MSG_NOTFOUND, "Library not found or access denied.\n");
            return;
        }
        if (object_store_get_owner(name, length, &owner) == 0) {
            console_failure(OPEN400I_MSG_EXISTS, "An object with that name already exists.\n");
            return;
        }
        result = data_queue_create_keyed_as(user_id, name, length, (uint32_t)maxlen,
                                            (uint32_t)keylen);
        if (result != 0) {
            dq_report(result);
            return;
        }
        command_completed = 1;
        console_write_text("Data queue created; room for ");
        console_write_u32(data_queue_capacity((uint32_t)maxlen));
        console_write_text(" entries.\n");
        return;
    }
    if (which == 1) {
        uint32_t text_length = 0;
        while (cursor[text_length] != '\0') ++text_length;
        if (text_length == 0) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: SNDDTAQ library/name text\n");
            return;
        }
        result = data_queue_send_as(user_id, name, length, cursor, text_length);
        if (result < 0) {
            dq_report(result);
            return;
        }
        command_completed = 1;
        console_write_text("Entry sent; ");
        console_write_u32((uint32_t)result);
        console_write_text(" waiting.\n");
        return;
    }
    if (which == 2) {
        result = data_queue_load_as(user_id, name, length);
        if (result != 0) {
            dq_report(result);
            return;
        }
        uint32_t count = data_queue_count();
        console_write_text("Data queue ");
        console_write_text(name);
        console_write_text(": MAXLEN(");
        console_write_u32(data_queue_maxlen());
        if (data_queue_keylen() != 0) {
            console_write_text(") KEYLEN(");
            console_write_u32(data_queue_keylen());
        }
        console_write_text("), ");
        console_write_u32(count);
        console_write_text(" entries, room for ");
        console_write_u32(data_queue_capacity(data_queue_maxlen()) - count);
        console_write_text(" more.\n");
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t entry_length = 0;
            const char *entry = data_queue_entry(i, &entry_length);
            console_write_text("  ");
            console_write_u32_padded(i + 1U, 4);
            console_write_bytes(entry, entry_length);
            console_write_text("\n");
        }
        command_completed = 1;
        return;
    }
    result = data_queue_clear_as(user_id, name, length);
    if (result != 0) {
        dq_report(result);
        return;
    }
    command_completed = 1;
    console_write_text("Data queue cleared.\n");
}

/*
 * Record-file commands. `which`: 0 CRTPF lib/file RCDLEN(n), 1 ADDRCD
 * lib/file text, 2 CHGRCD lib/file rrn text, 3 DLTRCD lib/file rrn,
 * 4 DSPPFM lib/file, 5 CLRPFM lib/file.
 */
/* Prints a list name (10 bytes, blank-padded) without its blanks. */
static void console_write_list_name(const char *name)
{
    uint32_t used = 0;
    while (used < 10U && name[used] != ' ') ++used;
    console_write_bytes(name, used);
}

/*
 * Authorization lists (2026-12-06), see kernel/object_store.c. `which`:
 * 0 CRTAUTL name, 1 DLTAUTL name, 2 ADDAUTLE name profile [*USE|*CHANGE],
 * 3 RMVAUTLE name profile, 4 DSPAUTL [name]. Anyone may create a list and
 * becomes its owner; the owner or a security administrator changes or
 * deletes it; anyone may display lists. GRTOBJAUT obj AUTL(name) secures an
 * object with one. Up to 8 lists of 16 profiles. Unlike IBM i there is no
 * *PUBLIC entry on a list, no *EXCLUDE, and no *AUTLMGT.
 */
static void command_authorization_list_body(uint32_t user_id, const char *arguments, int which);

static void command_authorization_list(uint32_t user_id, const char *arguments, int which)
{
    object_store_transaction_begin();
    command_authorization_list_body(user_id, arguments, which);
    command_transaction_end();
}

static void command_authorization_list_body(uint32_t user_id, const char *arguments, int which)
{
    static const char usage[] =
        "Usage: CRTAUTL name, DLTAUTL name, ADDAUTLE name profile [*USE|*CHANGE], RMVAUTLE name profile, DSPAUTL [name]\n";
    const char *cursor = arguments;
    char list[12], profile_name[10], level[10], extra[2];
    uint32_t list_length = command_next_token(&cursor, list, sizeof(list));
    uint32_t profile_length = which == 2 || which == 3
        ? command_next_token(&cursor, profile_name, sizeof(profile_name)) : 0U;
    uint32_t level_length = which == 2 ? command_next_token(&cursor, level, sizeof(level)) : 0U;
    int change = level_length != 0 && command_equals(level, "*CHANGE");
    if ((list_length == 0 && which != 4) || list_length > 10U ||
        ((which == 2 || which == 3) && (profile_length == 0 || profile_length > 8U)) ||
        (level_length != 0 && !change && !command_equals(level, "*USE")) ||
        command_next_token(&cursor, extra, sizeof(extra)) != 0) {
        console_write_text(usage);
        return;
    }
    int damaged = 0;
    (void)object_store_autl_count(&damaged);
    if (damaged)
        console_write_text("Note: the authorization list table was damaged and is ignored until a new list replaces it.\n");
    if (which == 4) {
        command_completed = 1;
        const char *name = 0;
        uint32_t owner = 0, count = 0;
        for (uint32_t index = 0;
             object_store_autl_get(index, &name, &owner, &count) == 0; ++index) {
            if (list_length != 0 && (int)index != object_store_autl_index(list, list_length))
                continue;
            console_write_text("Authorization list ");
            console_write_list_name(name);
            console_write_text(", owner ");
            console_write_owner(owner, 0);
            console_write_text(", ");
            console_write_u32(count);
            console_write_text(" entries\n");
            uint32_t entry_user = 0, entry_level = 0;
            for (uint32_t e = 0; object_store_autl_entry(index, e, &entry_user, &entry_level) == 0; ++e) {
                console_write_text("  ");
                console_write_owner(entry_user, 9U);
                console_write_text(entry_level == 2U ? "*CHANGE\n" : "*USE\n");
            }
        }
        if (list_length != 0 && object_store_autl_index(list, list_length) < 0) {
            command_completed = 0;
            console_failure(OPEN400I_MSG_NOTFOUND, "Authorization list not found.\n");
        }
        return;
    }
    int result;
    if (which == 0) {
        result = object_store_autl_create(list, list_length, user_id);
        if (result == -17) { console_write_text("An authorization list with that name exists.\n"); return; }
        if (result == -28) { console_failure(OPEN400I_MSG_FULL, "No room for another authorization list (8).\n"); return; }
        if (result == -22) { console_write_text(usage); return; }
        if (result != 0) { console_failure(OPEN400I_MSG_STORAGE, "Authorization list change failed.\n"); return; }
        audit_record(AUDIT_EVENT_CRTAUTL, user_id, list, 0U);
        command_completed = 1;
        console_write_text("Authorization list created.\n");
        return;
    }
    uint32_t owner = 0;
    if (object_store_autl_owner(list, list_length, &owner) != 0) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Authorization list not found.\n");
        return;
    }
    if (owner != user_id && !profile_store_is_admin(user_id)) {
        console_failure(OPEN400I_MSG_AUTH, "Not authorized: only the list's owner or a security administrator can change it.\n");
        return;
    }
    if (which == 1) {
        result = object_store_autl_delete(list, list_length);
        if (result == -16) {
            console_write_text("The list still secures objects; release them first (RVKOBJAUT object AUTL).\n");
            return;
        }
        if (result != 0) { console_failure(OPEN400I_MSG_STORAGE, "Authorization list change failed.\n"); return; }
        audit_record(AUDIT_EVENT_DLTAUTL, user_id, list, 0U);
        command_completed = 1;
        console_write_text("Authorization list deleted.\n");
        return;
    }
    int profile_index = profile_store_find(profile_name);
    if (profile_index < 0) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Profile not found.\n");
        return;
    }
    const struct open400i_user_profile *target = profile_store_get((uint32_t)profile_index);
    uint32_t new_level = which == 2 ? (change ? 2U : 1U) : 0U;
    result = object_store_autl_set(list, list_length, target->user_id, new_level);
    if (result == -61) { console_failure(OPEN400I_MSG_NODATA, "That profile is not on the list.\n"); return; }
    if (result == -28) { console_failure(OPEN400I_MSG_FULL, "The list is full (16 entries).\n"); return; }
    if (result != 0) { console_failure(OPEN400I_MSG_STORAGE, "Authorization list change failed.\n"); return; }
    audit_record(which == 2 ? AUDIT_EVENT_ADDAUTLE : AUDIT_EVENT_RMVAUTLE, user_id,
                 target->name, new_level);
    command_completed = 1;
    console_write_text(which == 2 ? "Entry added or changed.\n" : "Entry removed.\n");
}

/*
 * Save files (2026-12-06): SAVLIB LIB(lib) SAVF(lib/name) copies every
 * object of a library you own that you can read into one ordinary object,
 * the save file; RSTLIB SAVF(lib/name) [RSTLIB(lib)] puts them back (into
 * the saved library, or another one), and DSPSAVF SAVF(lib/name) lists a
 * save file. Format "O4SF0001": library name (16, zero-filled), object
 * count (4), then per object: name length (1, the part after "LIB/"),
 * authority flags (1: 1 public read, 2 group read, 4 group change), two
 * zero bytes, value length (4), the name, the value; then FNV-1a over all
 * of it. The whole save file must fit in one object (16384 bytes).
 *
 * Larger libraries (2026-12-06) are saved as the same image cut into parts:
 * the save file object and lib/name.2 ... lib/name.8, each "O4SF0002": the
 * library (16), part number and part count (2 each), the whole image's
 * length and FNV (4 each), a slice of the image, and FNV over the part.
 * Restoring checks every part against the image's length and FNV, so parts
 * of two different saves never mix. A part name needs room for ".n", so a
 * multi-part save file's name is at most 13 characters.
 *
 * Several libraries (2026-12-11): SAVLIB LIB(a b ...) saves up to 8 into
 * one save file, format "O4SF0003": library count (1), three zero bytes,
 * the library names (16 each), object count (4), then the entries as in
 * O4SF0001 except that the third byte is the entry's library (0-7). One
 * library is still saved as O4SF0001. RSTLIB SAVF() [LIB(a ...)] restores
 * all of them, or those named; RSTLIB(lib) works when one is restored.
 *
 * Differences from IBM i: the save file is an ordinary object (no CRTSAVF,
 * no tape or optical devices), there is no SAVOBJ, members, or change
 * dates; private authorities and authorization lists are not saved, and
 * restored objects belong to the profile that restores them.
 */
#define SAVF_HEADER_BYTES 28U
#define SAVF_MAX_PARTS 8U
#define SAVF_PART_HEADER 36U
#define SAVF_PART_PAYLOAD (OPEN400I_OBJECT_MAX_BYTES - SAVF_PART_HEADER - 4U)
#define SAVF_IMAGE_MAX (SAVF_MAX_PARTS * SAVF_PART_PAYLOAD)
static uint8_t savf_buffer[SAVF_IMAGE_MAX];
static uint8_t savf_part[OPEN400I_OBJECT_MAX_BYTES];
static uint32_t savf_loaded_parts;
#define SAVF_LIBRARY_MAX 8U
/* What savf_load found: the libraries, the objects and where they start. */
static uint32_t savf_library_count, savf_object_count, savf_entries_at;
static char savf_libraries[SAVF_LIBRARY_MAX][16];

/* lib/name.N for part N (2-8) of a save file; 0 if the name gets too long. */
static int savf_part_name(const char *savf, uint32_t savf_length, uint32_t part,
                          char out[OPEN400I_OBJECT_NAME_BYTES], uint32_t *length)
{
    uint32_t short_length = 0;
    while (short_length < savf_length && savf[savf_length - 1U - short_length] != '/')
        ++short_length;
    if (short_length + 2U > 15U || savf_length + 2U >= OPEN400I_OBJECT_NAME_BYTES) return 0;
    for (uint32_t i = 0; i < savf_length; ++i) out[i] = savf[i];
    out[savf_length] = '.';
    out[savf_length + 1U] = (char)('0' + part);
    out[savf_length + 2U] = '\0';
    *length = savf_length + 2U;
    return 1;
}

/*
 * Puts a multi-part save file (part 1 already in savf_part, got bytes) back
 * together into savf_buffer. Returns the image length, or 0 (part number
 * printed when one is missing or does not belong).
 */
static uint32_t savf_assemble(uint32_t user_id, const char *savf, uint32_t savf_length,
                              uint32_t got)
{
    uint32_t parts = 0, image_length = 0, image_hash = 0, filled = 0;
    for (uint32_t part = 1; ; ++part) {
        if (part != 1U) {
            char name[OPEN400I_OBJECT_NAME_BYTES];
            uint32_t length = 0;
            int read = savf_part_name(savf, savf_length, part, name, &length)
                ? object_store_get_as(user_id, name, length, savf_part, sizeof(savf_part)) : -2;
            got = read < 0 ? 0U : (uint32_t)read;
        }
        int ok = got >= SAVF_PART_HEADER + 5U &&
                 job_queue_checksum(savf_part, got - 4U) == job_log_get_be32(savf_part, got - 4U) &&
                 savf_part[7] == '2' && savf_part[24] == 0 && savf_part[25] == part &&
                 savf_part[26] == 0;
        if (ok && part == 1U) {
            parts = savf_part[27];
            image_length = job_log_get_be32(savf_part, 28);
            image_hash = job_log_get_be32(savf_part, 32);
            ok = parts >= 2U && parts <= SAVF_MAX_PARTS && image_length <= SAVF_IMAGE_MAX;
        }
        ok = ok && savf_part[27] == parts && job_log_get_be32(savf_part, 28) == image_length &&
             job_log_get_be32(savf_part, 32) == image_hash &&
             filled + (got - SAVF_PART_HEADER - 4U) <= image_length;
        if (!ok) {
            console_write_text("Save file part ");
            console_write_u32(part);
            console_write_text(" is missing, damaged, or from another save.\n");
            return 0;
        }
        for (uint32_t i = SAVF_PART_HEADER; i < got - 4U; ++i) savf_buffer[filled++] = savf_part[i];
        if (part == parts) break;
    }
    if (filled != image_length || job_queue_checksum(savf_buffer, filled) != image_hash) return 0;
    savf_loaded_parts = parts;
    return filled;
}
static uint8_t savf_objects[OPEN400I_OBJECT_LIST_MAX_BYTES];

static int savf_keyword_name(const char *arguments, const char *keyword, char *out,
                             uint32_t *length, int library_only)
{
    char raw[OPEN400I_OBJECT_NAME_BYTES + 2U];
    int got = script_keyword_value(arguments, keyword, raw, sizeof(raw));
    if (got <= 0 || got >= (int)OPEN400I_OBJECT_NAME_BYTES) return got == -1 ? -1 : 0;
    uint32_t slash = 0;
    for (uint32_t i = 0; i < (uint32_t)got; ++i) {
        char c = raw[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (c == ' ') return 0;
        if (c == '/') ++slash;
        out[i] = c;
    }
    out[got] = '\0';
    *length = (uint32_t)got;
    if (library_only ? slash != 0 || got > 15 : slash != 1 || out[0] == '/' ||
        out[got - 1] == '/') return 0;
    if (is_system_library(out, (uint32_t)got) || is_library_marker(out, (uint32_t)got)) return 0;
    return 1;
}

/*
 * LIB(a b ...) or another keyword's list of up to 8 library names, folded
 * to uppercase: the count, -1 when the keyword is absent, 0 when it is not
 * valid (a name repeated, too long, or a system library).
 */
static int savf_keyword_libraries(const char *arguments, const char *keyword,
                                  char names[SAVF_LIBRARY_MAX][16])
{
    char raw[SAVF_LIBRARY_MAX * 16U + 2U];
    int got = script_keyword_value(arguments, keyword, raw, sizeof(raw));
    if (got == -1) return -1;
    if (got <= 0) return 0;
    uint32_t count = 0;
    for (uint32_t i = 0; raw[i] != '\0';) {
        while (raw[i] == ' ') ++i;
        if (raw[i] == '\0') break;
        if (count >= SAVF_LIBRARY_MAX) return 0;
        uint32_t n = 0;
        while (raw[i] != '\0' && raw[i] != ' ') {
            char c = raw[i++];
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if (c == '/' || n >= 15U) return 0;
            names[count][n++] = c;
        }
        names[count][n] = '\0';
        if (is_system_library(names[count], n)) return 0;
        for (uint32_t k = 0; k < count; ++k) {
            uint32_t same = 0;
            while (same <= n && names[k][same] == names[count][same]) ++same;
            if (same > n) return 0;
        }
        ++count;
    }
    return (int)count;
}

/* Loads and checks a save file into savf_buffer; returns its length or 0. */
static uint32_t savf_load(uint32_t user_id, const char *name, uint32_t length)
{
    int got = object_store_get_as(user_id, name, length, savf_part, sizeof(savf_part));
    if (got < 0) {
        console_write_text(got == -2 ? "Save file not found.\n"
                                     : "Save file read failed or access denied.\n");
        return 0;
    }
    static const char magic[8] = {'O','4','S','F','0','0','0','1'};
    uint32_t size = (uint32_t)got;
    savf_loaded_parts = 1;
    int multi = size > 8U;
    for (uint32_t i = 0; multi && i < 7U; ++i) multi = savf_part[i] == (uint8_t)magic[i];
    if (multi && savf_part[7] == '2') {
        size = savf_assemble(user_id, name, length, size);
    } else {
        for (uint32_t i = 0; i < size; ++i) savf_buffer[i] = savf_part[i];
    }
    int ok = size >= SAVF_HEADER_BYTES + 4U;
    for (uint32_t i = 0; ok && i < 7U; ++i) ok = savf_buffer[i] == (uint8_t)magic[i];
    int several = ok && savf_buffer[7] == '3';
    ok = ok && (savf_buffer[7] == '1' || several);
    ok = ok && job_queue_checksum(savf_buffer, size - 4U) ==
                   job_log_get_be32(savf_buffer, size - 4U);
    /* The libraries: one at offset 8 (O4SF0001), or a list (O4SF0003). */
    uint32_t libraries = 1, count_at = 24;
    if (ok && several) {
        libraries = savf_buffer[8];
        count_at = 12U + 16U * libraries;
        ok = libraries >= 2U && libraries <= SAVF_LIBRARY_MAX && count_at + 8U <= size;
    }
    for (uint32_t l = 0; ok && l < libraries; ++l) {
        uint32_t from = several ? 12U + 16U * l : 8U;
        ok = savf_buffer[from] != 0;
        for (uint32_t i = 0; i < 16U; ++i) savf_libraries[l][i] = (char)savf_buffer[from + i];
        savf_libraries[l][15] = '\0';
    }
    /* Walk the entries: they must end exactly at the checksum. */
    uint32_t at = count_at + 4U;
    savf_entries_at = at;
    savf_library_count = libraries;
    uint32_t count = ok ? job_log_get_be32(savf_buffer, count_at) : 0U;
    savf_object_count = count;
    for (uint32_t i = 0; ok && i < count; ++i) {
        if (at + 8U > size - 4U) { ok = 0; break; }
        uint32_t name_length = savf_buffer[at];
        uint32_t value_length = job_log_get_be32(savf_buffer, at + 4U);
        if (name_length == 0 || name_length > 15U || value_length > size ||
            savf_buffer[at + 2U] >= libraries ||
            at + 8U + name_length + value_length > size - 4U) { ok = 0; break; }
        at += 8U + name_length + value_length;
    }
    if (!ok || at != size - 4U) {
        console_failure(OPEN400I_MSG_DAMAGED, "Not a save file, or the save file is damaged.\n");
        return 0;
    }
    return size;
}

static void command_save_restore(uint32_t user_id, const char *arguments, int which)
{
    static const char usage[] =
        "Usage: SAVLIB LIB(lib ...) SAVF(lib/name), RSTLIB SAVF(lib/name) [LIB(lib ...)] [RSTLIB(lib)], DSPSAVF SAVF(lib/name)\n";
    char savf[OPEN400I_OBJECT_NAME_BYTES], library[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t savf_length = 0, library_length = 0;
    if (savf_keyword_name(arguments, "SAVF", savf, &savf_length, 0) != 1) {
        console_write_text(usage);
        return;
    }
    /* SAVLIB: the libraries to save; RSTLIB: those to restore (all if none). */
    static char chosen[SAVF_LIBRARY_MAX][16];
    int chosen_count = which == 2 ? -1 : savf_keyword_libraries(arguments, "LIB", chosen);
    int got_library = which == 1
        ? savf_keyword_name(arguments, "RSTLIB", library, &library_length, 1) : -1;
    if (got_library == 0 || chosen_count == 0 || (which == 0 && chosen_count < 0) ||
        (which == 2 && (script_keyword_value(arguments, "LIB", library, sizeof(library)) != -1 ||
                        script_keyword_value(arguments, "RSTLIB", library, sizeof(library)) != -1)) ||
        (which == 0 && script_keyword_value(arguments, "RSTLIB", library, sizeof(library)) != -1)) {
        console_write_text(usage);
        return;
    }
    if (which == 0) {
        for (int l = 0; l < chosen_count; ++l) {
            uint32_t n = 0;
            while (chosen[l][n] != '\0') ++n;
            if (!library_exists_for_user(user_id, chosen[l], n)) {
                console_failure(OPEN400I_MSG_NOTFOUND, "Library not found, or not yours: ");
                console_write_text(chosen[l]);
                console_write_text(".\n");
                return;
            }
        }
        int count = object_store_list_as(user_id, savf_objects, sizeof(savf_objects));
        if (count < 0) {
            console_failure(OPEN400I_MSG_STORAGE, "Object list failed.\n");
            return;
        }
        /* One library: O4SF0001; several: O4SF0003 with the list. */
        uint32_t several = chosen_count > 1 ? 1U : 0U;
        uint32_t count_at = several ? 12U + 16U * (uint32_t)chosen_count : 24U;
        for (uint32_t i = 0; i < count_at + 4U; ++i) savf_buffer[i] = 0;
        static const char magic[8] = {'O','4','S','F','0','0','0','1'};
        for (uint32_t i = 0; i < 8U; ++i) savf_buffer[i] = (uint8_t)magic[i];
        if (several) {
            savf_buffer[7] = '3';
            savf_buffer[8] = (uint8_t)chosen_count;
        }
        for (int l = 0; l < chosen_count; ++l)
            for (uint32_t i = 0; chosen[l][i] != '\0'; ++i)
                savf_buffer[(several ? 12U + 16U * (uint32_t)l : 8U) + i] = (uint8_t)chosen[l][i];
        for (library_length = 0; chosen[0][library_length] != '\0'; ++library_length)
            library[library_length] = chosen[0][library_length];
        uint32_t at = count_at + 4U, saved = 0;
        for (int i = 0; i < count; ++i) {
            const char *name = (const char *)(savf_objects +
                (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
            uint32_t length = 0;
            while (length < OPEN400I_OBJECT_NAME_BYTES && name[length] != '\0') ++length;
            if (is_library_marker(name, length)) continue;
            /* Which of the chosen libraries holds it, if any. */
            int index = -1;
            for (int l = 0; l < chosen_count && index < 0; ++l) {
                uint32_t n = 0;
                while (chosen[l][n] != '\0' && n < length && name[n] == chosen[l][n]) ++n;
                if (chosen[l][n] == '\0' && n + 1U < length && name[n] == '/') {
                    index = l;
                    library_length = n;
                }
            }
            if (index < 0) continue;
            if (length == savf_length || (length == savf_length + 2U &&
                                          name[savf_length] == '.' &&
                                          name[savf_length + 1U] >= '2' &&
                                          name[savf_length + 1U] <= '8')) {
                uint32_t same = 0;
                while (same < savf_length && name[same] == savf[same]) ++same;
                if (same == savf_length) continue; /* not the save file or its parts */
            }
            uint32_t owner = 0, group = 0, flags = 0;
            if (object_store_get_authority(name, length, &owner, &group, &flags) != 0)
                continue;
            /* The value is read straight into its place in the image, so
             * objects of up to 128 KiB (2026-12-10) need no second buffer. */
            uint32_t short_length = length - library_length - 1U;
            uint32_t value_at = at + 8U + short_length;
            int value = value_at + 4U < sizeof(savf_buffer)
                ? object_store_get_as(user_id, name, length, savf_buffer + value_at,
                                      sizeof(savf_buffer) - value_at - 4U)
                : -28;
            if (value == -28) {
                console_failure(OPEN400I_MSG_FULL, "The library does not fit in a save file (8 parts of 16384 bytes); nothing saved.\n");
                return;
            }
            if (value < 0) continue; /* not readable by you: not saved */
            savf_buffer[at] = (uint8_t)short_length;
            savf_buffer[at + 1U] = (uint8_t)flags;
            savf_buffer[at + 2U] = (uint8_t)index;
            savf_buffer[at + 3U] = 0;
            job_log_put_be32(savf_buffer, at + 4U, (uint32_t)value);
            at += 8U;
            for (uint32_t c = 0; c < short_length; ++c)
                savf_buffer[at++] = (uint8_t)name[library_length + 1U + c];
            at += (uint32_t)value;
            ++saved;
        }
        job_log_put_be32(savf_buffer, count_at, saved);
        job_log_put_be32(savf_buffer, at, job_queue_checksum(savf_buffer, at));
        for (library_length = 0; chosen[0][library_length] != '\0'; ++library_length)
            library[library_length] = chosen[0][library_length];
        uint32_t savf_library = 0;
        while (savf_library < savf_length && savf[savf_library] != '/') ++savf_library;
        uint32_t existing_owner = 0;
        if (!library_exists_for_user(user_id, savf, savf_library) &&
            object_store_get_owner(savf, savf_length, &existing_owner) != 0) {
            console_failure(OPEN400I_MSG_NOTFOUND, "Save file library not found or access denied.\n");
            return;
        }
        uint32_t image = at + 4U;
        uint32_t parts = image <= OPEN400I_OBJECT_MAX_BYTES
            ? 1U : (image + SAVF_PART_PAYLOAD - 1U) / SAVF_PART_PAYLOAD;
        char part_name[OPEN400I_OBJECT_NAME_BYTES];
        uint32_t part_length = 0;
        if (parts > 1U && !savf_part_name(savf, savf_length, 2U, part_name, &part_length)) {
            console_failure(OPEN400I_MSG_INPUT, "This library needs a save file in parts; its name may have at most 13 characters.\n");
            return;
        }
        /* Parts 2..n first, then part 1, which names how many there are. */
        uint32_t image_hash = job_queue_checksum(savf_buffer, image);
        for (uint32_t part = parts; part >= 1U && parts > 1U; --part) {
            uint32_t from = (part - 1U) * SAVF_PART_PAYLOAD;
            uint32_t slice = image - from < SAVF_PART_PAYLOAD ? image - from : SAVF_PART_PAYLOAD;
            for (uint32_t i = 0; i < SAVF_PART_HEADER; ++i) savf_part[i] = 0;
            static const char magic2[8] = {'O','4','S','F','0','0','0','2'};
            for (uint32_t i = 0; i < 8U; ++i) savf_part[i] = (uint8_t)magic2[i];
            for (uint32_t i = 0; i < library_length; ++i) savf_part[8U + i] = (uint8_t)library[i];
            savf_part[25] = (uint8_t)part;
            savf_part[27] = (uint8_t)parts;
            job_log_put_be32(savf_part, 28, image);
            job_log_put_be32(savf_part, 32, image_hash);
            for (uint32_t i = 0; i < slice; ++i) savf_part[SAVF_PART_HEADER + i] = savf_buffer[from + i];
            uint32_t end = SAVF_PART_HEADER + slice;
            job_log_put_be32(savf_part, end, job_queue_checksum(savf_part, end));
            int written;
            if (part == 1U) {
                written = object_store_put_as(user_id, savf, savf_length, savf_part, end + 4U);
            } else {
                (void)savf_part_name(savf, savf_length, part, part_name, &part_length);
                written = object_store_put_as(user_id, part_name, part_length, savf_part, end + 4U);
            }
            if (written != 0) {
                console_failure(OPEN400I_MSG_AUTH, "Save file write failed or access denied.\n");
                return;
            }
        }
        if (parts == 1U &&
            object_store_put_as(user_id, savf, savf_length, savf_buffer, image) != 0) {
            console_failure(OPEN400I_MSG_AUTH, "Save file write failed or access denied.\n");
            return;
        }
        /* Parts an earlier, larger save left behind are no longer needed. */
        for (uint32_t part = parts + 1U; part <= SAVF_MAX_PARTS; ++part)
            if (savf_part_name(savf, savf_length, part, part_name, &part_length))
                (void)object_store_delete_as(user_id, part_name, part_length);
        command_completed = 1;
        console_write_u32(saved);
        console_write_text(" object(s)");
        if (several) {
            console_write_text(" from ");
            console_write_u32((uint32_t)chosen_count);
            console_write_text(" libraries");
        }
        console_write_text(" saved, ");
        console_write_u32(image);
        console_write_text(" bytes");
        if (parts > 1U) {
            console_write_text(" in ");
            console_write_u32(parts);
            console_write_text(" parts");
        }
        console_write_text(".\n");
        return;
    }
    uint32_t size = savf_load(user_id, savf, savf_length);
    if (size == 0) return;
    uint32_t count = savf_object_count;
    if (which == 2) {
        command_completed = 1;
        console_write_text("Save file ");
        console_write_bytes(savf, savf_length);
        console_write_text(savf_library_count > 1U ? ": libraries " : ": library ");
        for (uint32_t l = 0; l < savf_library_count; ++l) {
            if (l != 0) console_write_text(" ");
            console_write_text(savf_libraries[l]);
        }
        console_write_text(", ");
        console_write_u32(count);
        console_write_text(" object(s)");
        if (savf_loaded_parts > 1U) {
            console_write_text(", in ");
            console_write_u32(savf_loaded_parts);
            console_write_text(" parts");
        }
        console_write_text("\n");
        uint32_t at = savf_entries_at;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t name_length = savf_buffer[at];
            uint32_t value_length = job_log_get_be32(savf_buffer, at + 4U);
            console_write_text("  ");
            uint32_t shown = name_length;
            if (savf_library_count > 1U) {
                /* Several libraries: LIB/NAME. */
                const char *owner_library = savf_libraries[savf_buffer[at + 2U]];
                console_write_text(owner_library);
                console_write_text("/");
                for (uint32_t n = 0; owner_library[n] != '\0'; ++n) ++shown;
                ++shown;
            }
            console_write_bytes((const char *)savf_buffer + at + 8U, name_length);
            for (uint32_t pad = shown; pad < (savf_library_count > 1U ? 24U : 16U); ++pad)
                console_write_bytes(" ", 1);
            console_write_u32(value_length);
            console_write_text(" bytes\n");
            at += 8U + name_length + value_length;
        }
        return;
    }
    /* RSTLIB: which saved libraries; each target must be yours, or is created. */
    uint32_t wanted = 0; /* bit per saved library */
    if (chosen_count < 0) {
        wanted = (1U << savf_library_count) - 1U;
    } else {
        for (int c = 0; c < chosen_count; ++c) {
            uint32_t found = SAVF_LIBRARY_MAX;
            for (uint32_t l = 0; l < savf_library_count && found == SAVF_LIBRARY_MAX; ++l) {
                uint32_t n = 0;
                while (chosen[c][n] != '\0' && savf_libraries[l][n] == chosen[c][n]) ++n;
                if (chosen[c][n] == '\0' && savf_libraries[l][n] == '\0') found = l;
            }
            if (found == SAVF_LIBRARY_MAX) {
                console_failure(OPEN400I_MSG_NOTFOUND, "Library not in the save file: ");
                console_write_text(chosen[c]);
                console_write_text(".\n");
                return;
            }
            wanted |= 1U << found;
        }
    }
    uint32_t wanted_count = 0;
    for (uint32_t l = 0; l < savf_library_count; ++l) wanted_count += (wanted >> l) & 1U;
    if (got_library == 1 && wanted_count != 1U) {
        console_failure(OPEN400I_MSG_INPUT, "RSTLIB(lib) restores one library; name it with LIB().\n");
        return;
    }
    char targets[SAVF_LIBRARY_MAX][16];
    for (uint32_t l = 0; l < savf_library_count; ++l) {
        if (((wanted >> l) & 1U) == 0) continue;
        if (got_library != 1) {
            for (library_length = 0; savf_libraries[l][library_length] != '\0'; ++library_length)
                library[library_length] = savf_libraries[l][library_length];
            library[library_length] = '\0';
        }
        for (uint32_t i = 0; i <= library_length; ++i) targets[l][i] = library[i];
        char marker[OPEN400I_OBJECT_NAME_BYTES];
        uint32_t marker_length = 0;
        if (!make_library_marker(library, library_length, marker, &marker_length)) {
            console_write_text(usage);
            return;
        }
        if (!library_exists_for_user(user_id, library, library_length)) {
            uint32_t other = 0;
            if (object_store_get_owner(marker, marker_length, &other) == 0) {
                console_write_text("The library belongs to another profile: ");
                console_write_text(library);
                console_write_text(".\n");
                return;
            }
            uint8_t signature[12];
            build_library_signature(signature, user_id);
            if (object_store_put_as(user_id, marker, marker_length, signature, sizeof(signature)) != 0) {
                console_failure(OPEN400I_MSG_STORAGE, "Library creation failed.\n");
                return;
            }
            console_write_text(savf_library_count > 1U ? "Library created: " : "Library created.\n");
            if (savf_library_count > 1U) {
                console_write_text(library);
                console_write_text(".\n");
            }
        }
    }
    uint32_t at = savf_entries_at, restored = 0, skipped = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t entry_library = savf_buffer[at + 2U];
        if (((wanted >> entry_library) & 1U) == 0) {
            at += 8U + savf_buffer[at] + job_log_get_be32(savf_buffer, at + 4U);
            continue;
        }
        library_length = 0;
        while (targets[entry_library][library_length] != '\0') {
            library[library_length] = targets[entry_library][library_length];
            ++library_length;
        }
        uint32_t name_length = savf_buffer[at];
        uint32_t flags = savf_buffer[at + 1U];
        uint32_t value_length = job_log_get_be32(savf_buffer, at + 4U);
        char name[OPEN400I_OBJECT_NAME_BYTES];
        uint32_t length = 0;
        for (; length < library_length; ++length) name[length] = library[length];
        name[length++] = '/';
        int fits = length + name_length < OPEN400I_OBJECT_NAME_BYTES;
        for (uint32_t c = 0; fits && c < name_length; ++c)
            name[length++] = (char)savf_buffer[at + 8U + c];
        name[fits ? length : 0] = '\0';
        const uint8_t *value = savf_buffer + at + 8U + name_length;
        at += 8U + name_length + value_length;
        if (!fits || object_store_put_as(user_id, name, length, value, value_length) != 0) {
            ++skipped;
            console_write_text("  Not restored: ");
            console_write_bytes(name, fits ? length : 0U);
            console_write_text("\n");
            continue;
        }
        /*
         * Public/group flags come back only when the restorer owns the
         * object; each change rewrites the value, so only differing ones.
         */
        uint32_t owner = 0, group = 0, now = 0;
        if (object_store_get_authority(name, length, &owner, &group, &now) == 0 &&
            owner == user_id) {
            if ((now & 1U) != (flags & 1U))
                (void)object_store_set_public_read_as(user_id, name, length, (flags & 1U) != 0);
            if ((now & 4U) != (flags & 4U))
                (void)object_store_set_group_change_as(user_id, name, length, (flags & 4U) != 0);
            if (object_store_get_authority(name, length, &owner, &group, &now) == 0 &&
                (now & 2U) != (flags & 2U))
                (void)object_store_set_group_read_as(user_id, name, length, (flags & 2U) != 0);
        }
        ++restored;
    }
    command_completed = skipped == 0;
    console_write_u32(restored);
    console_write_text(" object(s) restored");
    if (skipped != 0) {
        console_write_text(", ");
        console_write_u32(skipped);
        console_write_text(" not restored");
    }
    console_write_text(".\n");
}

/* The SQL subset in kernel/sql.c, and what it needs from here. */
void open400i_sql_failure(uint32_t message_id, const char *text)
{
    console_failure(message_id, text);
}

int open400i_sql_create_file(uint32_t user_id, const char *crtpf_arguments)
{
    command_completed = 0;
    command_record_file(user_id, crtpf_arguments, 0);
    return command_completed;
}

int open400i_sql_create_index(uint32_t user_id, const char *crtlf_arguments)
{
    command_completed = 0;
    command_record_file(user_id, crtlf_arguments, 20);
    return command_completed;
}

int open400i_sql_delete_object(uint32_t user_id, const char *name)
{
    command_completed = 0;
    command_delete_object(user_id, name);
    return command_completed;
}

/*
 * CRTLF library/lf PFILE(library/file) KEYFLD(a [*DESCEND] ...)
 * [UNIQUE(*YES|*NO)] (2026-12-07): a logical file, another key over a
 * physical file's records (see kernel/record_file.c). DSPDBR library/file
 * lists the logical files over a physical file.
 */
static void command_logical_file(uint32_t user_id, const char *arguments, int create)
{
    char name[OPEN400I_OBJECT_NAME_BYTES];
    const char *cursor = arguments;
    uint32_t length = command_object_name(&cursor, name);
    if (length == 0) return;
    while (*cursor == ' ') ++cursor;
    if (!create) {
        if (*cursor != '\0') {
            console_failure(OPEN400I_MSG_INPUT, "Usage: DSPDBR library/file\n");
            return;
        }
        if (!pf_load(user_id, name, length)) return;
        if (record_file_is_logical()) {
            uint32_t physical_length = 0;
            const char *physical = record_file_physical(&physical_length);
            console_write_text("Logical file ");
            console_write_bytes(name, length);
            console_write_text(" is built over ");
            console_write_bytes(physical, physical_length);
            console_write_text(".\n");
            command_completed = 1;
            return;
        }
        uint32_t count = record_file_logical_count();
        command_completed = 1;
        console_write_text("Files built over ");
        console_write_bytes(name, length);
        console_write_text(": ");
        console_write_u32(count);
        console_write_text("\n");
        for (uint32_t i = 0; i < count; ++i) {
            const char *logical = 0;
            const uint8_t *codes = 0;
            int unique = 0;
            uint32_t keys = record_file_logical(i, &logical, &unique, &codes);
            uint32_t used = OPEN400I_OBJECT_NAME_BYTES;
            while (used > 0 && logical[used - 1U] == ' ') --used;
            console_write_text("  ");
            console_write_bytes(logical, used);
            console_write_text(unique ? "  unique key:" : "  key:");
            for (uint32_t k = 0; k < keys; ++k) {
                const char *field_name = 0;
                char type = 0;
                uint32_t field_length = 0, offset = 0;
                record_file_field(codes[k] & 0x7FU, &field_name, &type, &field_length, &offset);
                uint32_t name_used = 0;
                while (name_used < 10U && field_name[name_used] != ' ') ++name_used;
                console_write_text(" ");
                console_write_bytes(field_name, name_used);
                if ((codes[k] & 0x80U) != 0) console_write_text(" *DESCEND");
            }
            console_write_text("\n");
        }
        return;
    }
    static const char usage[] =
        "Usage: CRTLF library/lf PFILE(library/file) KEYFLD(field [*DESCEND] ...) [UNIQUE(*YES|*NO)]\n";
    char physical[OPEN400I_OBJECT_NAME_BYTES];
    char key[100];
    int physical_got = script_keyword_value(cursor, "PFILE", physical, sizeof(physical));
    int key_got = script_keyword_value(cursor, "KEYFLD", key, sizeof(key));
    int unique = pf_parse_unique(cursor, 0);
    static char key_names[80];
    uint8_t descending[8];
    uint32_t keys = key_got > 0 ? pf_parse_key_list(key, key_names, descending) : 0U;
    uint32_t slash = 0;
    while (physical_got > 0 && slash < (uint32_t)physical_got && physical[slash] != '/') ++slash;
    if (physical_got <= 0 || slash == 0 || slash + 1U >= (uint32_t)physical_got ||
        keys == 0 || unique < 0) {
        console_failure(OPEN400I_MSG_INPUT, usage);
        return;
    }
    uint32_t owner = 0;
    slash = 0;
    while (name[slash] != '/') ++slash;
    if (!library_exists_for_user(user_id, name, slash)) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Library not found or access denied.\n");
        return;
    }
    if (object_store_get_owner(name, length, &owner) == 0) {
        console_failure(OPEN400I_MSG_EXISTS, "An object with that name already exists.\n");
        return;
    }
    uint32_t clash = 0;
    int result = record_file_create_logical_as(user_id, name, length, physical,
                                               (uint32_t)physical_got, key_names, descending,
                                               keys, unique, &clash);
    if (result == -2) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Physical file not found.\n");
    } else if (result == -74) {
        console_failure(OPEN400I_MSG_DAMAGED, "PFILE must be a physical file with fields (CRTPF ... FIELDS()).\n");
    } else if (result == -22) {
        console_failure(OPEN400I_MSG_INPUT, "KEYFLD names a field the file does not have.\n");
    } else if (result == -17) {
        console_write_text("Duplicate key: record ");
        console_write_u32(clash);
        console_failure(OPEN400I_MSG_EXISTS, " repeats another record's key, so the key cannot be unique.\n");
    } else if (result == -28) {
        console_failure(OPEN400I_MSG_FULL, "No room: a file has at most 8 logical files, and its header must fit.\n");
    } else if (result != 0) {
        console_failure_result(result, "Logical file not created (no authority or storage error).\n");
    } else {
        command_completed = 1;
        console_write_text("Logical file created over ");
        console_write_bytes(physical, (uint32_t)physical_got);
        console_write_text(".\n");
    }
}

static void job_yield(void);

uint32_t open400i_job_now(void)
{
    return console_capture_active ? script_job_number : console_job_id;
}

/* Record locks wait this long in scripts (2026-12-10). */
#define RECORD_LOCK_WAIT_SECONDS 10

static void record_lock_report(const char *name, uint32_t length, uint32_t rrn, uint32_t holder)
{
    console_write_text("Record ");
    console_write_u32(rrn);
    console_write_text(" of ");
    console_write_bytes(name, length);
    console_write_text(" is locked by job ");
    console_write_u32(holder);
    console_failure(OPEN400I_MSG_LOCKED, ".\n");
}

/*
 * Before a job changes or deletes record rrn of the loaded file: waits (up
 * to `seconds`, giving way to the other jobs) while another job holds it,
 * reloading the file each time. 1 when the job may go on; 0 when the lock
 * stayed or the record went away (reported).
 */
static int record_lock_wait(uint32_t user_id, const char *name, uint32_t length,
                            uint32_t rrn, uint32_t seconds)
{
    uint32_t job = open400i_job_now();
    uint64_t start = console_timebase();
    for (;;) {
        uint32_t holder = record_lock_holder(name, length, rrn);
        if (holder == 0 || holder == job) return 1;
        if (job == 0 || console_timebase() - start >= open400i_timebase_hz * (uint64_t)seconds) {
            record_lock_report(name, length, rrn, holder);
            return 0;
        }
        uint64_t poll_start = console_timebase();
        while (console_timebase() - poll_start < open400i_timebase_hz / 20U) job_yield();
        if (!pf_load(user_id, name, length)) return 0;
        if (rrn > pf_slots || pf_slot(rrn)[0] != 1U) {
            console_write_text("Record ");
            console_write_u32(rrn);
            console_failure(OPEN400I_MSG_NODATA, " not found.\n");
            return 0;
        }
    }
}

/*
 * Message files (2026-12-11): an object holding message descriptions, each
 * an ID (three letters, four digits), a severity (0-99) and a text of up
 * to 80 characters in which &1 to &9 stand for the words of the message
 * data. CRTMSGF lib/name creates one; ADDMSGD MSGID() MSGF() MSG() [SEV()]
 * adds a description (CHG(*YES) replaces one), RMVMSGD MSGID() MSGF()
 * removes it and DSPMSGD MSGF() [MSGID()] lists them. Scripts use them with
 * SNDUSRMSG MSGID() MSGF() [MSGDTA()] and RTVMSG. Unlike IBM i there is no
 * second-level text, no replies or defaults kept in the description, no
 * message data types (the data is words) and no CCSID.
 * Layout: the line "O4MF0001", then one line per description,
 * "ID SEV text" (SEV two digits), in the order they were added.
 *
 * MSGF(*SYSTEM) (2026-12-13) is the system's own message file, built into
 * the kernel: a text for each OPN ID a failing command sets. It cannot be
 * changed; RTVMSG takes it when MSGF() is left out and the ID is OPNnnnn.
 */
static int message_id_valid(char *text);
#define MSGF_TEXT_MAX 80U
#define MSGF_ENTRY_MAX 100U
static char msgf_buffer[OPEN400I_OBJECT_MAX_BYTES];
static uint32_t msgf_used;
static const char msgf_magic[] = "O4MF0001\n";

static const char msgf_system[] =
    "O4MF0001\n"
    "OPN0001 30 Command &1 failed.\n"
    "OPN0002 30 &1 was not found.\n"
    "OPN0003 30 Called program or script &1 failed.\n"
    "OPN0005 50 Storage error while working on &1.\n"
    "OPN0013 40 Not authorized to &1.\n"
    "OPN0016 20 Record &2 of &1 is locked by another job.\n"
    "OPN0017 20 &1 already exists.\n"
    "OPN0022 30 Input for &1 is not valid.\n"
    "OPN0028 40 &1 is full.\n"
    "OPN0039 30 Library &1 is not empty.\n"
    "OPN0061 20 No such record, entry, key or member in &1.\n"
    "OPN0074 40 &1 is damaged, or not that kind of object.\n"
    "OPN0090 30 A value is too long for &1.\n";

static int msgf_is_system(const char *name, uint32_t length)
{
    static const char system_name[] = "*SYSTEM";
    if (length != 7U) return 0;
    for (uint32_t i = 0; i < 7U; ++i) {
        char c = name[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (c != system_name[i]) return 0;
    }
    return 1;
}

/* Loads a message file; 0, or a negative result after printing why. */
static int msgf_load(uint32_t user_id, const char *name, uint32_t length, int quiet)
{
    if (msgf_is_system(name, length)) {
        msgf_used = sizeof(msgf_system) - 1U;
        for (uint32_t i = 0; i <= msgf_used; ++i) msgf_buffer[i] = msgf_system[i];
        return 0;
    }
    int result = object_store_get_as(user_id, name, length, msgf_buffer,
                                     sizeof(msgf_buffer) - 1U);
    if (result < 0) {
        if (!quiet) {
            if (result == -2)
                console_failure(OPEN400I_MSG_NOTFOUND, "Message file not found.\n");
            else if (result == -13 || result == -1)
                console_failure(OPEN400I_MSG_AUTH, "Not authorized to the message file.\n");
            else
                console_failure(OPEN400I_MSG_STORAGE, "Message file could not be read.\n");
        }
        return result;
    }
    int valid = result >= 9;
    for (uint32_t i = 0; valid && i < 9U; ++i)
        if (msgf_buffer[i] != msgf_magic[i]) valid = 0;
    if (!valid) {
        if (!quiet) console_failure(OPEN400I_MSG_DAMAGED, "Not a message file, or it is damaged.\n");
        return -74;
    }
    msgf_used = (uint32_t)result;
    msgf_buffer[msgf_used] = '\0';
    return 0;
}

/* The offset of ID's line in the loaded file, or -1. */
static int msgf_find(const char *id)
{
    for (uint32_t at = 9U; at < msgf_used;) {
        uint32_t i = 0;
        while (i < 7U && msgf_buffer[at + i] == id[i]) ++i;
        if (i == 7U && msgf_buffer[at + 7U] == ' ') return (int)at;
        while (at < msgf_used && msgf_buffer[at] != '\n') ++at;
        ++at;
    }
    return -1;
}

static uint32_t msgf_line_length(uint32_t at)
{
    uint32_t n = 0;
    while (at + n < msgf_used && msgf_buffer[at + n] != '\n') ++n;
    return n;
}

/*
 * The text of message ID in a message file, with &1..&9 replaced by the
 * words of data (cut at 95 characters), and its severity. 1 if found; 0
 * after printing why.
 */
static int msgf_text(uint32_t user_id, const char *file, const char *id, const char *data,
                     char out[96], uint32_t *severity)
{
    uint32_t file_length = 0;
    while (file[file_length] != '\0') ++file_length;
    if (msgf_load(user_id, file, file_length, 0) != 0) return 0;
    int at = msgf_find(id);
    if (at < 0) {
        console_failure(OPEN400I_MSG_NODATA, "Message ");
        console_write_text(id);
        console_write_text(" is not in ");
        console_write_text(file);
        console_write_text(".\n");
        return 0;
    }
    uint32_t line = msgf_line_length((uint32_t)at);
    const char *text = msgf_buffer + at;
    *severity = (uint32_t)(text[8] - '0') * 10U + (uint32_t)(text[9] - '0');
    /* The data's words. */
    const char *words[9];
    uint32_t word_lengths[9], word_count = 0;
    for (uint32_t i = 0; data != 0 && data[i] != '\0' && word_count < 9U;) {
        while (data[i] == ' ') ++i;
        if (data[i] == '\0') break;
        words[word_count] = data + i;
        uint32_t n = 0;
        while (data[i] != '\0' && data[i] != ' ') ++i, ++n;
        word_lengths[word_count++] = n;
    }
    uint32_t length = 0;
    for (uint32_t i = 11U; i < line && length < 95U; ++i) {
        if (text[i] == '&' && i + 1U < line && text[i + 1U] >= '1' && text[i + 1U] <= '9') {
            uint32_t w = (uint32_t)(text[i + 1U] - '1');
            for (uint32_t n = 0; w < word_count && n < word_lengths[w] && length < 95U; ++n)
                out[length++] = words[w][n];
            ++i;
            continue;
        }
        out[length++] = text[i];
    }
    out[length] = '\0';
    return 1;
}

static void command_message_file(uint32_t user_id, const char *arguments, int which)
{
    static const char usage[] =
        "Usage: CRTMSGF library/name; ADDMSGD MSGID(abcnnnn) MSGF(library/name) MSG(text) [SEV(0-99)] [CHG(*YES)];\n"
        "  RMVMSGD MSGID(abcnnnn) MSGF(library/name); DSPMSGD MSGF(library/name|*SYSTEM) [MSGID(abcnnnn)]\n";
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t length;
    if (which == 0) {
        const char *cursor = arguments;
        length = command_object_name(&cursor, name);
        if (length == 0) return;
        while (*cursor == ' ') ++cursor;
        if (*cursor != '\0') {
            console_failure(OPEN400I_MSG_INPUT, usage);
            return;
        }
        uint32_t slash = 0, owner = 0;
        while (name[slash] != '/') ++slash;
        if (!library_exists_for_user(user_id, name, slash)) {
            console_failure(OPEN400I_MSG_NOTFOUND, "Library not found or access denied.\n");
            return;
        }
        if (object_store_get_owner(name, length, &owner) == 0) {
            console_failure(OPEN400I_MSG_EXISTS, "An object with that name already exists.\n");
            return;
        }
        if (object_store_put_as(user_id, name, length, msgf_magic, 9U) != 0) {
            console_failure(OPEN400I_MSG_STORAGE, "Message file could not be created.\n");
            return;
        }
        command_completed = 1;
        console_write_text("Message file created.\n");
        return;
    }
    char raw[OPEN400I_OBJECT_NAME_BYTES + 2U];
    int got = script_keyword_value(arguments, "MSGF", raw, sizeof(raw));
    if (got <= 0) {
        console_failure(OPEN400I_MSG_INPUT, usage);
        return;
    }
    const char *cursor = raw;
    if (msgf_is_system(raw, (uint32_t)got)) {
        if (which != 3) {
            console_failure(OPEN400I_MSG_AUTH, "The system message file cannot be changed.\n");
            return;
        }
        for (uint32_t i = 0; i <= 7U; ++i) name[i] = "*SYSTEM"[i];
        length = 7U;
    } else {
        length = command_object_name(&cursor, name);
        if (length == 0) return;
    }
    char id[12];
    got = script_keyword_value(arguments, "MSGID", id, sizeof(id));
    if ((got == -1 && which != 3) || (got != -1 && (got <= 0 || !message_id_valid(id)))) {
        console_failure(OPEN400I_MSG_INPUT, "MSGID() takes three letters and four digits, as USR0001.\n");
        return;
    }
    if (got == -1) id[0] = '\0';
    if (msgf_load(user_id, name, length, 0) != 0) return;
    int at = id[0] != '\0' ? msgf_find(id) : -1;
    if (which == 3) {
        console_write_text("Message file ");
        console_write_text(name);
        console_write_text(":\n  ID       SEV  TEXT\n");
        uint32_t shown = 0;
        for (uint32_t p = 9U; p < msgf_used;) {
            uint32_t line = msgf_line_length(p);
            if (id[0] == '\0' || (int)p == at) {
                console_write_text("  ");
                console_write_bytes(msgf_buffer + p, 7U);
                console_write_text("  ");
                console_write_bytes(msgf_buffer + p + 8U, 2U);
                console_write_text("   ");
                console_write_bytes(msgf_buffer + p + 11U, line - 11U);
                console_write_text("\n");
                ++shown;
            }
            p += line + 1U;
        }
        if (id[0] != '\0' && shown == 0) {
            console_failure(OPEN400I_MSG_NODATA, "No such message in the file.\n");
            return;
        }
        if (shown == 0) console_write_text("  (no message descriptions)\n");
        command_completed = 1;
        return;
    }
    if (which == 2) {
        if (at < 0) {
            console_failure(OPEN400I_MSG_NODATA, "No such message in the file.\n");
            return;
        }
        uint32_t line = msgf_line_length((uint32_t)at) + 1U;
        for (uint32_t i = (uint32_t)at; i + line < msgf_used; ++i)
            msgf_buffer[i] = msgf_buffer[i + line];
        msgf_used -= line;
    } else {
        char text[MSGF_TEXT_MAX + 2U], severity_text[8], change[8];
        got = script_keyword_value(arguments, "MSG", text, sizeof(text));
        if (got == -2) {
            console_failure(OPEN400I_MSG_TOOLONG, "MSG() takes up to 80 characters.\n");
            return;
        }
        int32_t severity = 0;
        int got_severity = script_keyword_value(arguments, "SEV", severity_text, sizeof(severity_text));
        int got_change = script_keyword_value(arguments, "CHG", change, sizeof(change));
        int replace = got_change > 0 && command_equals(change, "*YES");
        if (got <= 0 || (got_severity != -1 && (got_severity <= 0 ||
            !script_parse_integer(severity_text, &severity) || severity < 0 || severity > 99)) ||
            (got_change != -1 && !replace && !(got_change > 0 && command_equals(change, "*NO")))) {
            console_failure(OPEN400I_MSG_INPUT, usage);
            return;
        }
        for (int32_t i = 0; i < got; ++i)
            if (text[i] == '\n' || (uint8_t)text[i] < 0x20U) text[i] = ' ';
        if (at >= 0 && !replace) {
            console_failure(OPEN400I_MSG_EXISTS, "The message is already in the file (CHG(*YES) replaces it).\n");
            return;
        }
        if (at >= 0) {
            uint32_t line = msgf_line_length((uint32_t)at) + 1U;
            for (uint32_t i = (uint32_t)at; i + line < msgf_used; ++i)
                msgf_buffer[i] = msgf_buffer[i + line];
            msgf_used -= line;
        }
        uint32_t entries = 0;
        for (uint32_t i = 9U; i < msgf_used; ++i) entries += msgf_buffer[i] == '\n';
        if (entries >= MSGF_ENTRY_MAX) {
            console_failure(OPEN400I_MSG_FULL, "The message file holds 100 descriptions.\n");
            return;
        }
        char *line = msgf_buffer + msgf_used;
        for (uint32_t i = 0; i < 7U; ++i) line[i] = id[i];
        line[7] = ' ';
        line[8] = (char)('0' + severity / 10);
        line[9] = (char)('0' + severity % 10);
        line[10] = ' ';
        for (int32_t i = 0; i < got; ++i) line[11 + i] = text[i];
        line[11 + got] = '\n';
        msgf_used += 12U + (uint32_t)got;
    }
    if (object_store_put_as(user_id, name, length, msgf_buffer, msgf_used) != 0) {
        console_failure(OPEN400I_MSG_AUTH, "Message file update failed (no authority or storage error).\n");
        return;
    }
    command_completed = 1;
    console_write_text(which == 2 ? "Message description removed.\n"
                       : at >= 0 ? "Message description replaced.\n"
                                 : "Message description added.\n");
}

static void command_record_file_body(uint32_t user_id, const char *arguments, int which);

static void command_record_file(uint32_t user_id, const char *arguments, int which)
{
    object_store_transaction_begin();
    command_record_file_body(user_id, arguments, which);
    command_transaction_end();
}

static void command_record_file_body(uint32_t user_id, const char *arguments, int which)
{
    if (which >= 22) {
        command_message_file(user_id, arguments, which - 22);
        return;
    }
    if (which == 19) {
        /* A script job's statements belong to that job; the console's to 0. */
        uint32_t session = console_capture_active ? script_job_number : console_job_id;
        if (sql_execute(user_id, session, arguments)) command_completed = 1;
        return;
    }
    if (which == 20 || which == 21) {
        command_logical_file(user_id, arguments, which == 20);
        return;
    }
    if (which >= 16) {
        command_save_restore(user_id, arguments, which - 16);
        return;
    }
    if (which >= 11) {
        command_authorization_list(user_id, arguments, which - 11);
        return;
    }
    if (which >= 6 && which <= 9) {
        command_data_queue(user_id, arguments, which - 6);
        return;
    }
    char name[OPEN400I_OBJECT_NAME_BYTES];
    const char *cursor = arguments;
    uint32_t length = command_object_name(&cursor, name);
    if (length == 0) return;
    while (*cursor == ' ') ++cursor;
    if (which == 0) {
        static char field_names[80];
        static char field_types[8];
        static uint8_t field_lengths[8];
        uint8_t key_codes[8];
        uint32_t field_count = 0, key_fields = 0, key_count = 0;
        int unique = 1, keyed = 0;
        char probe[4];
        int with_fields = script_keyword_value(cursor, "FIELDS", probe, sizeof(probe)) != -1;
        if (with_fields) {
            field_count = pf_parse_fields(cursor, field_names, field_types,
                                          field_lengths, &key_fields, key_codes,
                                          &key_count, &unique, &keyed);
            if (field_count == 0) return;
        }
        char raw[8];
        int32_t rcdlen = 0, keylen = 0;
        int key_given = script_keyword_value(cursor, "KEYLEN", raw, sizeof(raw));
        if (key_given > 0 && !script_parse_integer(raw, &keylen)) keylen = -1;
        if (!with_fields &&
            (script_keyword_value(cursor, "RCDLEN", raw, sizeof(raw)) <= 0 ||
             !script_parse_integer(raw, &rcdlen) || rcdlen < 1 ||
             rcdlen > (int32_t)PF_MAX_RCDLEN || key_given == -2 ||
             (key_given > 0 && (keylen < 1 || keylen > rcdlen)))) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: CRTPF library/file RCDLEN(1-128) [KEYLEN(1-RCDLEN)] or FIELDS(...)\n");
            return;
        }
        uint32_t slash = 0;
        while (name[slash] != '/') ++slash;
        uint32_t owner = 0;
        if (!library_exists_for_user(user_id, name, slash)) {
            console_failure(OPEN400I_MSG_NOTFOUND, "Library not found or access denied.\n");
            return;
        }
        if (object_store_get_owner(name, length, &owner) == 0) {
            console_failure(OPEN400I_MSG_EXISTS, "An object with that name already exists.\n");
            return;
        }
        int any_places = 0;
        for (uint32_t i = 0; with_fields && i < field_count; ++i)
            if (pf_new_places[i] != 0) any_places = 1;
        if (any_places && !keyed) {
            /* Decimal places live in the O4PF0004 header: the same key there. */
            for (uint32_t k = 0; k < key_fields; ++k) key_codes[k] = (uint8_t)k;
            key_count = key_fields;
            keyed = 1;
        }
        if (keyed) {
            record_file_next_places(pf_new_places, field_count);
            record_file_start_keyed(field_count, field_names, field_types, field_lengths,
                                    key_codes, key_count, unique);
        }
        else if (with_fields)
            record_file_start_fields(field_count, field_names, field_types,
                                     field_lengths, key_fields);
        else
            record_file_start((uint32_t)rcdlen, key_given > 0 ? (uint32_t)keylen : 0U);
        if (!pf_save(user_id, name, length)) return;
        command_completed = 1;
        console_write_text("File created; room for ");
        console_write_u32(pf_capacity(pf_rcdlen));
        console_write_text(" records.\n");
        return;
    }
    if (!pf_load(user_id, name, length)) return;
    if (which == 10) {
        /* DSPFFD library/file: the field layout. */
        if (*cursor != '\0') {
            console_failure(OPEN400I_MSG_INPUT, "Usage: DSPFFD library/file\n");
            return;
        }
        command_completed = 1;
        uint32_t count = record_file_field_count();
        console_write_text("File ");
        console_write_bytes(name, length);
        if (count == 0) {
            console_write_text(" has no field definitions; each record is RCDLEN(");
            console_write_u32(pf_rcdlen);
            console_write_text(") characters.\n");
            return;
        }
        console_write_text(": ");
        console_write_u32(count);
        console_write_text(" field(s), RCDLEN(");
        console_write_u32(pf_rcdlen);
        console_write_text(")\n");
        if (record_file_is_logical()) {
            uint32_t physical_length = 0;
            const char *physical = record_file_physical(&physical_length);
            console_write_text("  Logical file over ");
            console_write_bytes(physical, physical_length);
            console_write_text("\n");
        }
        console_write_text("  FIELD       TYPE  LENGTH  FROM  KEY\n");
        for (uint32_t i = 0; i < count; ++i) {
            const char *field_name = 0;
            char type = 0;
            uint32_t field_length = 0, offset = 0;
            record_file_field(i, &field_name, &type, &field_length, &offset);
            console_write_text("  ");
            console_write_bytes(field_name, 10U);
            console_write_text("  ");
            console_write_bytes(&type, 1U);
            console_write_text("     ");
            console_write_u32_padded(field_length, 8);
            console_write_u32_padded(offset + 1U, 6);
            if (record_file_version() <= 3U) {
                console_write_text(offset < pf_keylen ? "yes\n" : "\n");
                continue;
            }
            uint32_t place = record_file_field_key(i);
            if (place != 0) {
                console_write_u32(place & 0x7FU);
                if ((place & 0x80U) != 0) console_write_text(" descending");
            }
            if (record_file_field_places(i) != 0) {
                console_write_text(place != 0 ? "  " : "   ");
                console_write_u32(record_file_field_places(i));
                console_write_text(" decimal place(s)");
            }
            console_write_text("\n");
        }
        if (record_file_version() >= 4U) {
            if (record_file_key_count() == 0)
                console_write_text("  No key: arrival order.\n");
            else
                console_write_text(record_file_key_is_unique()
                                   ? "  The key is unique.\n"
                                   : "  Keys may repeat; equal keys are in arrival order.\n");
        }
        return;
    }
    if (which == 1) {
        if (pf_slots >= pf_capacity(pf_rcdlen)) {
            console_failure(OPEN400I_MSG_FULL, "File is full.\n");
            return;
        }
        if (!pf_fill_record(pf_slot(pf_slots + 1U), cursor)) return;
        {
            uint32_t existing = pf_find_key(pf_slot(pf_slots + 1U), 0U);
            if (existing != 0) {
                console_write_text("Duplicate key; record ");
                console_write_u32(existing);
                console_write_text(" has it.\n");
                return;
            }
        }
        ++pf_slots;
        if (!pf_save(user_id, name, length)) return;
        command_completed = 1;
        console_write_text("Record ");
        console_write_u32(pf_slots);
        console_write_text(" added.\n");
    } else if (which == 2 || which == 3) {
        uint32_t rrn = pf_rrn(&cursor);
        if (rrn == 0) return;
        if (!record_lock_wait(user_id, name, length, rrn, RECORD_LOCK_WAIT_SECONDS)) return;
        while (*cursor == ' ') ++cursor;
        if (which == 2) {
            if (!pf_fill_record(pf_slot(rrn), cursor)) return;
            uint32_t existing = pf_find_key(pf_slot(rrn), rrn);
            if (existing != 0) {
                /* Nothing was saved; the buffer is reloaded by the next command. */
                console_write_text("Duplicate key; record ");
                console_write_u32(existing);
                console_write_text(" has it.\n");
                return;
            }
        } else {
            if (*cursor != '\0') {
                console_failure(OPEN400I_MSG_INPUT, "Usage: DLTRCD library/file rrn\n");
                return;
            }
            pf_slot(rrn)[0] = 0U;
        }
        if (!pf_save(user_id, name, length)) return;
        record_lock_release(name, length, rrn, open400i_job_now());
        command_completed = 1;
        console_write_text("Record ");
        console_write_u32(rrn);
        console_write_text(which == 2 ? " changed.\n" : " deleted.\n");
    } else if (which == 4) {
        uint32_t active = 0;
        for (uint32_t rrn = 1; rrn <= pf_slots; ++rrn)
            if (pf_slot(rrn)[0] == 1U) ++active;
        command_completed = 1;
        console_write_text("File ");
        console_write_bytes(name, length);
        if (record_file_is_logical()) {
            uint32_t physical_length = 0;
            const char *physical = record_file_physical(&physical_length);
            console_write_text(" (logical, over ");
            console_write_bytes(physical, physical_length);
            console_write_text(")");
        }
        console_write_text(": RCDLEN(");
        console_write_u32(pf_rcdlen);
        if (pf_keylen != 0) {
            console_write_text(") KEYLEN(");
            console_write_u32(pf_keylen);
        }
        console_write_text("), ");
        console_write_u32(active);
        console_write_text(" records, ");
        console_write_u32(pf_slots - active);
        console_write_text(" deleted, room for ");
        console_write_u32(pf_capacity(pf_rcdlen) - pf_slots);
        console_write_text(" more.\n  RRN   DATA\n");
        /* Arrival order, or key order for a keyed file, equal keys in
         * arrival order (n^2, n <= 4072). */
        uint32_t previous = 0;
        for (uint32_t shown = 0; shown < active; ++shown) {
            uint32_t next = 0;
            for (uint32_t rrn = 1; rrn <= pf_slots; ++rrn) {
                const uint8_t *slot = pf_slot(rrn);
                if (slot[0] != 1U) continue;
                if (pf_keylen == 0) {
                    if (rrn > previous) { next = rrn; break; }
                    continue;
                }
                if (previous != 0 && record_file_order_compare(rrn, previous) <= 0) continue;
                if (next == 0 || record_file_order_compare(rrn, next) < 0) next = rrn;
            }
            if (next == 0) break;
            previous = next;
            const uint8_t *slot = pf_slot(next);
            console_write_text("  ");
            console_write_u32_padded(next, 6);
            console_write_bytes((const char *)slot + 1, pf_rcdlen);
            console_write_text("|\n");
        }
    } else {
        if (*cursor != '\0') {
            console_failure(OPEN400I_MSG_INPUT, "Usage: CLRPFM library/file\n");
            return;
        }
        if (record_file_is_logical()) {
            console_failure(OPEN400I_MSG_INPUT, "CLRPFM clears a physical file; this is a logical file.\n");
            return;
        }
        uint32_t holder = record_lock_other_holder(name, length, open400i_job_now());
        if (holder != 0) {
            console_write_text("A record of the file is locked by job ");
            console_write_u32(holder);
            console_failure(OPEN400I_MSG_LOCKED, ".\n");
            return;
        }
        uint32_t cleared = pf_slots;
        pf_slots = 0;
        if (!pf_save(user_id, name, length)) return;
        command_completed = 1;
        console_write_text("File cleared; ");
        console_write_u32(cleared);
        console_write_text(" record slot(s) removed.\n");
    }
}

/*
 * RTVRCD FILE(library/file) RRN(n)|KEY(k)|KEYGT(k) [FIELD(name)] VAR(&name)
 * (scripts): copies a record, without its trailing blanks, into a *CHAR
 * variable: by RRN, by key, or (KEYGT) the record with the next higher key,
 * KEYGT() meaning the lowest. FIELD (2026-12-06, files with fields) copies
 * one field instead; a number field comes without leading zeros, so it
 * suits a *DEC variable. A missing record is a command failure, so
 * MONMSG EXEC(LEAVE) can end a read loop.
 */
static int script_retrieve_record(uint32_t user_id, const char *arguments)
{
    /* Runs before step substitution (VAR names a variable), so substitute here. */
    char raw_file[OPEN400I_OBJECT_NAME_BYTES];
    char raw_rrn[16];
    char raw_key[96];
    char file[96];
    char number[96];
    char key[96];
    int32_t rrn = 0;
    int by_rrn = script_keyword_value(arguments, "RRN", raw_rrn, sizeof(raw_rrn));
    int by_key = script_keyword_value(arguments, "KEY", raw_key, sizeof(raw_key));
    int next = 0;
    if (by_key == -1) {
        by_key = script_keyword_value(arguments, "KEYGT", raw_key, sizeof(raw_key));
        next = by_key >= 0;
    } else if (script_keyword_value(arguments, "KEYGT", raw_file, sizeof(raw_file)) != -1) {
        by_key = -2; /* KEY and KEYGT together */
    }
    if (script_keyword_value(arguments, "FILE", raw_file, sizeof(raw_file)) <= 0 ||
        script_substitute(raw_file, file) != 0 || by_key == -2 ||
        (by_rrn > 0) == (by_key >= 0) ||
        (by_rrn > 0 && (script_substitute(raw_rrn, number) != 0 ||
                        !script_parse_integer(number, &rrn) || rrn < 1)) ||
        (by_key >= 0 && script_substitute(raw_key, key) != 0)) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: RTVRCD FILE(library/file) RRN(n)|KEY(k)|KEYGT(k) VAR(&name) [LOCK(*YES) [WAIT(s)]]\n");
        return SCRIPT_ERROR;
    }
    uint32_t file_length = 0;
    while (file[file_length] != '\0') ++file_length;
    if (file_length == 0 || file_length >= OPEN400I_OBJECT_NAME_BYTES) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: RTVRCD FILE(library/file) RRN(n) VAR(&name)\n");
        return SCRIPT_ERROR;
    }
    /* LOCK(*YES) (2026-12-10): hold the record for this job; WAIT(0-60)
     * seconds (10 if not given) while another job holds it. */
    char raw_lock[8];
    int lock = 0;
    int got_lock = script_keyword_value(arguments, "LOCK", raw_lock, sizeof(raw_lock));
    if (got_lock != -1) {
        if (got_lock == 4 && raw_lock[0] == '*' && script_upper(raw_lock[1]) == 'Y' &&
            script_upper(raw_lock[2]) == 'E' && script_upper(raw_lock[3]) == 'S') lock = 1;
        else if (!(got_lock == 3 && raw_lock[0] == '*' && script_upper(raw_lock[1]) == 'N' &&
                   script_upper(raw_lock[2]) == 'O')) {
            console_failure(OPEN400I_MSG_INPUT, "RTVRCD LOCK takes *YES or *NO.\n");
            return SCRIPT_ERROR;
        }
    }
    char raw_wait[8];
    int32_t wait_seconds = RECORD_LOCK_WAIT_SECONDS;
    int got_wait = script_keyword_value(arguments, "WAIT", raw_wait, sizeof(raw_wait));
    if (got_wait != -1 && (!lock || got_wait <= 0 || !script_parse_integer(raw_wait, &wait_seconds) ||
                           wait_seconds < 0 || wait_seconds > 60)) {
        console_failure(OPEN400I_MSG_INPUT, "RTVRCD WAIT(seconds) goes with LOCK(*YES): 0-60.\n");
        return SCRIPT_ERROR;
    }
    uint64_t lock_start = console_timebase();
    for (;;) {
        if (!pf_load(user_id, file, file_length)) return SCRIPT_COMMAND_FAILED;
        if (by_key >= 0) {
            if (pf_keylen == 0) {
                console_write_text("KEY() and KEYGT() need a keyed file (CRTPF ... KEYLEN(n)).\n");
                return SCRIPT_ERROR;
            }
            /* The wanted key (key fields one after another), blank-padded. */
            static uint8_t wanted[PF_MAX_RCDLEN];
            uint32_t n = 0;
            while (key[n] != '\0' && n < pf_keylen) { wanted[n] = (uint8_t)key[n]; ++n; }
            if (key[n] != '\0') {
                console_failure(OPEN400I_MSG_TOOLONG, "Key is longer than KEYLEN.\n");
                return SCRIPT_COMMAND_FAILED;
            }
            for (; n < pf_keylen; ++n) wanted[n] = ' ';
            /* KEY: the first record with it; KEYGT: the first with a higher key
             * (any key when KEYGT() is empty). */
            rrn = (int32_t)record_file_position(!next ? OPEN400I_RECORD_EQ
                                                : key[0] == '\0' ? OPEN400I_RECORD_FIRST
                                                : OPEN400I_RECORD_GT, wanted, 0U, 0U);
            if (rrn == 0) {
                console_write_text(next ? "No higher key.\n" : "Key not found.\n");
                return SCRIPT_COMMAND_FAILED;
            }
        }
        if ((uint32_t)rrn > pf_slots || pf_slot((uint32_t)rrn)[0] != 1U) {
            console_write_text("Record ");
            console_write_u32((uint32_t)rrn);
            console_failure(OPEN400I_MSG_NODATA, " not found.\n");
            return SCRIPT_COMMAND_FAILED;
        }
        if (!lock) break;
        uint32_t holder = record_lock_holder(file, file_length, (uint32_t)rrn);
        if (holder == 0 || holder == open400i_job_now()) break;
        if (console_timebase() - lock_start >= open400i_timebase_hz * (uint64_t)wait_seconds) {
            record_lock_report(file, file_length, (uint32_t)rrn, holder);
            return SCRIPT_COMMAND_FAILED;
        }
        uint64_t poll_start = console_timebase();
        while (console_timebase() - poll_start < open400i_timebase_hz / 20U) job_yield();
    }
    if (lock) {
        if (open400i_job_now() == 0) {
            console_failure(OPEN400I_MSG_INPUT, "LOCK(*YES) works in a job (SBMJOB, RUNJOB).\n");
            return SCRIPT_ERROR;
        }
        if (record_lock_take(file, file_length, (uint32_t)rrn, open400i_job_now()) != 0) {
            console_failure(OPEN400I_MSG_FULL, "16 records are locked already; release one first.\n");
            return SCRIPT_COMMAND_FAILED;
        }
    }
    const char *data = (const char *)pf_slot((uint32_t)rrn) + 1;
    uint32_t used = pf_rcdlen;
    char field[16];
    int by_field = script_keyword_value(arguments, "FIELD", field, sizeof(field));
    char number_text[16];
    if (by_field != -1) {
        /* FIELD(name): only that field; a number loses its leading zeros. */
        int index = by_field > 0 ? record_file_find_field(field, (uint32_t)by_field) : -1;
        if (index < 0) {
            console_write_text(record_file_field_count() == 0
                ? "FIELD() needs a file with fields (CRTPF ... FIELDS()).\n"
                : "No such field in the file.\n");
            return SCRIPT_ERROR;
        }
        const char *field_name = 0;
        char type = 0;
        uint32_t field_length = 0, offset = 0;
        record_file_field((uint32_t)index, &field_name, &type, &field_length, &offset);
        data += offset;
        used = field_length;
        if (type == 'S') {
            used = pf_decimal_text((const uint8_t *)data, used,
                                   record_file_field_places((uint32_t)index), number_text);
            data = number_text;
        }
    }
    while (used != 0 && data[used - 1U] == ' ') --used;
    int stored = script_store_keyword(arguments, "VAR", data, used);
    if (stored <= 0) {
        if (stored == 0)
            console_failure(OPEN400I_MSG_INPUT, "Usage: RTVRCD FILE(library/file) RRN(n)|KEY(k)|KEYGT(k) VAR(&name)\n");
        return SCRIPT_ERROR;
    }
    return 0;
}

static void job_yield(void);

/* RLSRCD FILE(library/file) (2026-12-10, scripts): gives up the job's lock
 * on a record of the file, if it holds one. */
static int script_release_record(uint32_t user_id, const char *arguments)
{
    char raw_file[OPEN400I_OBJECT_NAME_BYTES];
    char file[96];
    if (script_keyword_value(arguments, "FILE", raw_file, sizeof(raw_file)) <= 0 ||
        script_substitute(raw_file, file) != 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: RLSRCD FILE(library/file)\n");
        return SCRIPT_ERROR;
    }
    uint32_t file_length = 0;
    while (file[file_length] != '\0') ++file_length;
    if (file_length == 0 || file_length >= OPEN400I_OBJECT_NAME_BYTES) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: RLSRCD FILE(library/file)\n");
        return SCRIPT_ERROR;
    }
    if (!pf_load(user_id, file, file_length)) return SCRIPT_COMMAND_FAILED;
    record_lock_release(file, file_length, 0, open400i_job_now());
    return 0;
}

/*
 * RCVDTAQ DTAQ(library/name) VAR(&name) [KEY(k) [ORDER(*EQ|*NE|*GT|*GE|*LT|
 * *LE)]] [WAIT(seconds)] (scripts): removes the oldest entry (with KEY, the
 * oldest whose key compares to k as ORDER says, default *EQ) and stores it
 * in a *CHAR variable. Without WAIT an empty queue or no matching key is a
 * command failure at once, so MONMSG can catch it. WAIT(1-60) (2026-12-06)
 * looks again every 50 ms until an entry comes or the time is up, then
 * fails the same way; under RUNJOB *ALL MAXACT(n) the other active jobs run
 * meanwhile, so one of them can send the entry. An entry longer than the
 * variable stays on the queue.
 */
static int script_receive_data_queue(uint32_t user_id, const char *arguments)
{
    char raw[OPEN400I_OBJECT_NAME_BYTES];
    char queue[96];
    char variable[16];
    int got = script_keyword_value(arguments, "VAR", variable, sizeof(variable));
    int index = got >= 2 && variable[0] == '&'
        ? script_var_find(variable + 1, (uint32_t)got - 1U) : -1;
    if (script_keyword_value(arguments, "DTAQ", raw, sizeof(raw)) <= 0 ||
        script_substitute(raw, queue) != 0 || index < 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: RCVDTAQ DTAQ(library/name) VAR(&name) [KEY(k) [ORDER(*EQ)]] [WAIT(s)]\n");
        return SCRIPT_ERROR;
    }
    char raw_key[40];
    char key[96];
    uint32_t key_length = 0;
    uint32_t order = OPEN400I_DTAQ_KEY_EQ;
    int got_key = script_keyword_value(arguments, "KEY", raw_key, sizeof(raw_key));
    if (got_key != -1) {
        if (got_key <= 0 || script_substitute(raw_key, key) != 0) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: RCVDTAQ ... KEY(k): k is 1-32 characters.\n");
            return SCRIPT_ERROR;
        }
        while (key[key_length] != '\0') ++key_length;
        if (key_length == 0 || key_length > OPEN400I_DATA_QUEUE_MAX_KEY) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: RCVDTAQ ... KEY(k): k is 1-32 characters.\n");
            return SCRIPT_ERROR;
        }
    }
    char raw_order[8];
    int got_order = script_keyword_value(arguments, "ORDER", raw_order, sizeof(raw_order));
    if (got_order != -1) {
        static const char orders[6][4] = {"*EQ", "*NE", "*GT", "*GE", "*LT", "*LE"};
        uint32_t found = 6U;
        for (uint32_t k = 0; got_order == 3 && k < 6U; ++k) {
            uint32_t n = 0;
            while (n < 3U && script_upper(raw_order[n]) == orders[k][n]) ++n;
            if (n == 3U) found = k;
        }
        if (got_key == -1 || found == 6U) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: RCVDTAQ ... KEY(k) ORDER(*EQ|*NE|*GT|*GE|*LT|*LE)\n");
            return SCRIPT_ERROR;
        }
        order = found;
    }
    char raw_wait[8];
    int32_t wait_seconds = 0;
    int got_wait = script_keyword_value(arguments, "WAIT", raw_wait, sizeof(raw_wait));
    if (got_wait != -1 &&
        (got_wait <= 0 || !script_parse_integer(raw_wait, &wait_seconds) ||
         wait_seconds < 1 || wait_seconds > 60)) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: RCVDTAQ ... WAIT(seconds), 1-60\n");
        return SCRIPT_ERROR;
    }
    const char *cursor = queue;
    char name[OPEN400I_OBJECT_NAME_BYTES];
    uint32_t length = command_object_name(&cursor, name);
    if (length == 0) return SCRIPT_ERROR;
    char text[OPEN400I_DATA_QUEUE_MAX_ENTRY];
    uint64_t wait_start = console_timebase();
    uint64_t wait_ticks = open400i_timebase_hz * (uint64_t)wait_seconds;
    int result;
    for (;;) {
        result = data_queue_receive_key_as(user_id, name, length, key, key_length,
                                           order, text, script_var_limits[index]);
        if ((result != -11 && result != -61) ||
            console_timebase() - wait_start >= wait_ticks) break;
        uint64_t poll_start = console_timebase();
        while (console_timebase() - poll_start < open400i_timebase_hz / 20U)
            job_yield();
    }
    if (result < 0) {
        dq_report(result);
        return SCRIPT_COMMAND_FAILED;
    }
    for (int n = 0; n < result; ++n) script_var_values[index][n] = text[n];
    script_var_values[index][result] = '\0';
    script_var_lengths[index] = (uint32_t)result;
    return 0;
}

/*
 * System reply list, SYSTEM/RPYLIST (2026-12-06; kernel-owned). Record:
 * "O4RPL001", entry count (4), up to RPYL_MAX entries in ascending
 * sequence order, then FNV-1a over everything before it. Entry (44 bytes):
 * sequence number (4, 1-9999), message ID (8: "*ANY" or three letters and
 * four digits, zero-filled), compare text (20, zero-filled; empty matches
 * any message), reply (12: "*DFT" or up to 10 characters, zero-filled).
 * Security administrators change it with ADDRPYLE / RMVRPYLE; WRKRPYLE
 * shows it. A script job that ran CHGJOB INQMSGRPY(*SYSRPYL) gets each
 * inquiry answered by the first entry whose ID and compare text match.
 * Unlike IBM i: 16 entries, the compare text matches anywhere in the
 * message text (no start position), no DUMP option, the list starts empty,
 * and message IDs are not checked against any message file.
 */
#define RPYL_MAX 16U
#define RPYL_HEADER 12U
#define RPYL_ENTRY 44U
static const char rpyl_name[] = "SYSTEM/RPYLIST";
static uint8_t rpyl_buffer[RPYL_HEADER + RPYL_MAX * RPYL_ENTRY + 4U];

/* Loads the reply list; returns its entry count (0 if none yet), or -1. */
static int rpyl_load(void)
{
    int got = object_store_get_as(0U, rpyl_name, sizeof(rpyl_name) - 1U,
                                  rpyl_buffer, sizeof(rpyl_buffer));
    if (got == -2) return 0;
    static const char magic[] = "O4RPL001";
    if (got < (int)(RPYL_HEADER + 4U)) return -1;
    for (uint32_t i = 0; i < 8U; ++i)
        if (rpyl_buffer[i] != (uint8_t)magic[i]) return -1;
    uint32_t count = job_log_get_be32(rpyl_buffer, 8);
    uint32_t end = RPYL_HEADER + count * RPYL_ENTRY;
    if (count > RPYL_MAX || (uint32_t)got != end + 4U ||
        job_queue_checksum(rpyl_buffer, end) != job_log_get_be32(rpyl_buffer, end))
        return -1;
    return (int)count;
}

static int rpyl_save(uint32_t count)
{
    static const char magic[] = "O4RPL001";
    for (uint32_t i = 0; i < 8U; ++i) rpyl_buffer[i] = (uint8_t)magic[i];
    job_log_put_be32(rpyl_buffer, 8, count);
    uint32_t end = RPYL_HEADER + count * RPYL_ENTRY;
    job_log_put_be32(rpyl_buffer, end, job_queue_checksum(rpyl_buffer, end));
    return object_store_put(rpyl_name, sizeof(rpyl_name) - 1U, rpyl_buffer, end + 4U);
}

/* Copies a zero-filled field of entry `entry` into out (NUL-terminated). */
static void rpyl_field(uint32_t entry, uint32_t offset, uint32_t width, char *out)
{
    const uint8_t *field = rpyl_buffer + RPYL_HEADER + entry * RPYL_ENTRY + offset;
    uint32_t n = 0;
    while (n < width && field[n] != 0) {
        out[n] = (char)field[n];
        ++n;
    }
    out[n] = '\0';
}

static void rpyl_put_field(uint32_t entry, uint32_t offset, uint32_t width, const char *text)
{
    uint8_t *field = rpyl_buffer + RPYL_HEADER + entry * RPYL_ENTRY + offset;
    uint32_t n = 0;
    for (; n < width && text[n] != '\0'; ++n) field[n] = (uint8_t)text[n];
    for (; n < width; ++n) field[n] = 0;
}

/* Folds text to uppercase; 1 if it is three letters and four digits. */
static int message_id_valid(char *text)
{
    uint32_t n = 0;
    for (; text[n] != '\0'; ++n) text[n] = script_upper(text[n]);
    if (n != 7U) return 0;
    for (uint32_t i = 0; i < 7U; ++i) {
        if (i < 3U ? (text[i] < 'A' || text[i] > 'Z') : (text[i] < '0' || text[i] > '9'))
            return 0;
    }
    return 1;
}

/* Loads the list for a change; prints why and returns -1 when damaged. */
static int rpyl_load_for_change(void)
{
    int count = rpyl_load();
    if (count < 0)
        console_failure(OPEN400I_MSG_DAMAGED, "The reply list is damaged; nothing changed.\n");
    return count;
}

/* ADDRPYLE SEQNBR(n) MSGID(id|*ANY) [CMPDTA(text)] RPY(reply|*DFT) */
static void command_add_reply_entry(uint32_t user_id, const char *arguments)
{
    if (!command_require_admin(user_id)) return;
    char sequence_text[8], id[12], compare[24], reply[16];
    int32_t sequence = 0;
    int got_sequence = script_keyword_value(arguments, "SEQNBR", sequence_text, sizeof(sequence_text));
    int got_id = script_keyword_value(arguments, "MSGID", id, sizeof(id));
    int got_compare = script_keyword_value(arguments, "CMPDTA", compare, sizeof(compare));
    int got_reply = script_keyword_value(arguments, "RPY", reply, sizeof(reply));
    if (got_id > 0 && command_equals(id, "*ANY")) {
        id[1] = 'A'; id[2] = 'N'; id[3] = 'Y';
    } else if (got_id > 0 && !message_id_valid(id)) {
        got_id = 0;
    }
    if (got_compare == -1) compare[0] = '\0';
    if (got_sequence <= 0 || !script_parse_integer(sequence_text, &sequence) ||
        sequence < 1 || sequence > 9999 || got_id <= 0 || got_compare == 0 ||
        got_compare == -2 || got_compare > 20 || got_reply <= 0 || got_reply > 10) {
        console_failure(OPEN400I_MSG_INPUT,
            "Usage: ADDRPYLE SEQNBR(1-9999) MSGID(abcnnnn|*ANY) [CMPDTA(text)] RPY(reply|*DFT)\n");
        return;
    }
    for (int i = 0; i < got_reply; ++i) reply[i] = script_upper(reply[i]);
    int loaded = rpyl_load_for_change();
    if (loaded < 0) return;
    uint32_t count = (uint32_t)loaded, at = 0;
    while (at < count &&
           job_log_get_be32(rpyl_buffer, RPYL_HEADER + at * RPYL_ENTRY) < (uint32_t)sequence)
        ++at;
    if (at < count &&
        job_log_get_be32(rpyl_buffer, RPYL_HEADER + at * RPYL_ENTRY) == (uint32_t)sequence) {
        console_failure(OPEN400I_MSG_EXISTS, "That sequence number is already in the reply list.\n");
        return;
    }
    if (count >= RPYL_MAX) {
        console_failure(OPEN400I_MSG_FULL, "The reply list is full (16 entries).\n");
        return;
    }
    for (uint32_t i = RPYL_HEADER + count * RPYL_ENTRY;
         i > RPYL_HEADER + at * RPYL_ENTRY; --i)
        rpyl_buffer[i - 1U + RPYL_ENTRY] = rpyl_buffer[i - 1U];
    job_log_put_be32(rpyl_buffer, RPYL_HEADER + at * RPYL_ENTRY, (uint32_t)sequence);
    rpyl_put_field(at, 4U, 8U, id);
    rpyl_put_field(at, 12U, 20U, compare);
    rpyl_put_field(at, 32U, 12U, reply);
    if (rpyl_save(count + 1U) != 0) {
        console_failure(OPEN400I_MSG_STORAGE, "The reply list could not be saved.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Reply list entry ");
    console_write_u32((uint32_t)sequence);
    console_write_text(" added.\n");
}

/* RMVRPYLE SEQNBR(n) */
static void command_remove_reply_entry(uint32_t user_id, const char *arguments)
{
    if (!command_require_admin(user_id)) return;
    char sequence_text[8];
    int32_t sequence = 0;
    if (script_keyword_value(arguments, "SEQNBR", sequence_text, sizeof(sequence_text)) <= 0 ||
        !script_parse_integer(sequence_text, &sequence) || sequence < 1 || sequence > 9999) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: RMVRPYLE SEQNBR(1-9999)\n");
        return;
    }
    int loaded = rpyl_load_for_change();
    if (loaded < 0) return;
    uint32_t count = (uint32_t)loaded, at = 0;
    while (at < count &&
           job_log_get_be32(rpyl_buffer, RPYL_HEADER + at * RPYL_ENTRY) != (uint32_t)sequence)
        ++at;
    if (at == count) {
        console_failure(OPEN400I_MSG_NODATA, "No reply list entry has that sequence number.\n");
        return;
    }
    for (uint32_t i = RPYL_HEADER + at * RPYL_ENTRY;
         i < RPYL_HEADER + (count - 1U) * RPYL_ENTRY; ++i)
        rpyl_buffer[i] = rpyl_buffer[i + RPYL_ENTRY];
    if (rpyl_save(count - 1U) != 0) {
        console_failure(OPEN400I_MSG_STORAGE, "The reply list could not be saved.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Reply list entry ");
    console_write_u32((uint32_t)sequence);
    console_write_text(" removed.\n");
}

/* WRKRPYLE: anyone signed on may look at the list. */
static void command_display_reply_list(void)
{
    int count = rpyl_load();
    if (count < 0) {
        console_failure(OPEN400I_MSG_DAMAGED, "The reply list is damaged.\n");
        return;
    }
    console_write_text("System reply list: ");
    console_write_u32((uint32_t)count);
    console_write_text(" of 16 entries\n");
    if (count == 0) return;
    console_write_text("  SEQ   MSGID    REPLY       COMPARE TEXT\n");
    for (uint32_t i = 0; i < (uint32_t)count; ++i) {
        char number[12], text[24];
        uint32_t length = script_format_integer(
            (int32_t)job_log_get_be32(rpyl_buffer, RPYL_HEADER + i * RPYL_ENTRY), number);
        number[length] = '\0';
        console_write_text("  ");
        console_write_padded(number, 6U);
        rpyl_field(i, 4U, 8U, text);
        console_write_padded(text, 9U);
        rpyl_field(i, 32U, 12U, text);
        console_write_padded(text, 12U);
        rpyl_field(i, 12U, 20U, text);
        console_write_text(text);
        console_write_text("\n");
    }
}

/* Inquiry answering for this job: CHGJOB INQMSGRPY(*RQD|*DFT|*SYSRPYL). */
#define INQUIRY_REQUIRED 0U
#define INQUIRY_DEFAULT 1U
#define INQUIRY_REPLY_LIST 2U
static uint32_t script_inquiry_mode;
/*
 * CHGJOB ENDSEV(n|*NONE) (2026-12-14): a command failure that no MONMSG
 * catches ends the job when its severity is n or more. *NONE (100, the
 * start of every job) keeps the old rule: object commands report and the
 * job goes on.
 */
#define SCRIPT_ENDSEV_NONE 100U
static uint32_t script_end_severity = SCRIPT_ENDSEV_NONE;

/*
 * CHGJOB INQMSGRPY(*RQD|*DFT|*SYSRPYL) (scripts, 2026-12-06): who answers
 * this job's inquiries. *RQD (the start of every job) asks the operator;
 * *DFT takes the inquiry's DFT() without asking; *SYSRPYL looks in the
 * system reply list first. Either falls back to asking the operator when
 * it has no answer. Unlike IBM i, CHGJOB changes nothing else and only the
 * running job, and SBMJOB has no INQMSGRPY.
 */
static int script_change_job(const char *arguments)
{
    static const char usage[] =
        "Usage: CHGJOB [INQMSGRPY(*RQD|*DFT|*SYSRPYL)] [ENDSEV(0-99|*NONE)]\n";
    char raw[12], severity_text[12];
    int got = script_keyword_value(arguments, "INQMSGRPY", raw, sizeof(raw));
    int got_severity = script_keyword_value(arguments, "ENDSEV", severity_text,
                                            sizeof(severity_text));
    uint32_t mode = script_inquiry_mode, end_severity = script_end_severity;
    if (got > 0 && command_equals(raw, "*RQD")) mode = INQUIRY_REQUIRED;
    else if (got > 0 && command_equals(raw, "*DFT")) mode = INQUIRY_DEFAULT;
    else if (got > 0 && command_equals(raw, "*SYSRPYL")) mode = INQUIRY_REPLY_LIST;
    else if (got != -1 || got_severity == -1) {
        console_failure(OPEN400I_MSG_INPUT, usage);
        return 0;
    }
    if (got_severity != -1) {
        int32_t value = 0;
        if (got_severity > 0 && command_equals(severity_text, "*NONE"))
            end_severity = SCRIPT_ENDSEV_NONE;
        else if (got_severity > 0 && script_parse_integer(severity_text, &value) &&
                 value >= 0 && value <= 99)
            end_severity = (uint32_t)value;
        else {
            console_failure(OPEN400I_MSG_INPUT, usage);
            return 0;
        }
    }
    script_inquiry_mode = mode;
    script_end_severity = end_severity;
    return 1;
}

/* Is reply (length bytes, uppercase) one of the inquiry's VALUES words? */
static int inquiry_reply_allowed(char words[8][11], uint32_t word_count,
                                 const char *reply, uint32_t length)
{
    if (word_count == 0) return 1;
    for (uint32_t w = 0; w < word_count; ++w) {
        uint32_t n = 0;
        while (n < length && words[w][n] == reply[n]) ++n;
        if (n == length && words[w][n] == '\0') return 1;
    }
    return 0;
}

/* Does text contain part (any case)? An empty part is everywhere. */
static int text_contains(const char *text, const char *part)
{
    for (uint32_t start = 0; ; ++start) {
        uint32_t n = 0;
        while (part[n] != '\0' && text[start + n] != '\0' &&
               script_upper(text[start + n]) == script_upper(part[n]))
            ++n;
        if (part[n] == '\0') return 1;
        if (text[start] == '\0') return 0;
    }
}

/*
 * Answers an inquiry without the operator if this job's INQMSGRPY allows:
 * copies the reply into out (11 bytes) and returns its length, or 0.
 */
static uint32_t inquiry_automatic_reply(const char *id, const char *message,
                                        char words[8][11], uint32_t word_count,
                                        const char *fallback, char out[11])
{
    if (script_inquiry_mode == INQUIRY_DEFAULT && fallback[0] != '\0') {
        uint32_t n = 0;
        for (; fallback[n] != '\0' && n < 10U; ++n) out[n] = fallback[n];
        out[n] = '\0';
        if (fallback[n] != '\0') return 0; /* longer than any reply */
        console_write_text("Reply (the default, INQMSGRPY(*DFT)): ");
        console_write_text(out);
        console_write_text("\n");
        return n;
    }
    if (script_inquiry_mode != INQUIRY_REPLY_LIST) return 0;
    int count = rpyl_load();
    if (count < 0) {
        console_write_text("The reply list is damaged; asking the operator.\n");
        return 0;
    }
    for (uint32_t i = 0; i < (uint32_t)count; ++i) {
        char entry_id[9], compare[21], reply[13];
        rpyl_field(i, 4U, 8U, entry_id);
        rpyl_field(i, 12U, 20U, compare);
        rpyl_field(i, 32U, 12U, reply);
        if (!command_equals(entry_id, "*ANY") && !command_equals(entry_id, id)) continue;
        if (!text_contains(message, compare)) continue;
        const char *answer = command_equals(reply, "*DFT") ? fallback : reply;
        uint32_t n = 0;
        for (; answer[n] != '\0' && n < 10U; ++n) out[n] = answer[n];
        out[n] = '\0';
        if (answer[n] != '\0') n = 0; /* longer than any reply */
        uint32_t sequence = job_log_get_be32(rpyl_buffer, RPYL_HEADER + i * RPYL_ENTRY);
        if (n == 0 || !inquiry_reply_allowed(words, word_count, out, n)) {
            console_write_text("Reply list entry ");
            console_write_u32(sequence);
            console_write_text(n == 0 ? " says *DFT, but the inquiry has no default; skipped.\n"
                                      : " gives a reply the inquiry does not allow; skipped.\n");
            continue;
        }
        console_write_text("Reply (reply list entry ");
        console_write_u32(sequence);
        console_write_text("): ");
        console_write_text(out);
        console_write_text("\n");
        return n;
    }
    return 0;
}

/*
 * SNDUSRMSG MSG(text) [VALUES(a b ...)] [DFT(v)] [MSGRPY(&var)] (scripts,
 * 2026-12-06). Without MSGRPY it shows an informational line. With MSGRPY
 * it is an inquiry: the job stops at the console until the operator types
 * a reply, which is folded to uppercase, checked against VALUES (up to 8,
 * each up to 10 characters) and stored in &var; an empty reply takes DFT.
 * The question and the reply are in the job log. MSGID(abcnnnn) (since
 * 2026-12-06) names the inquiry for the system reply list, which answers
 * it when the job ran CHGJOB INQMSGRPY(*SYSRPYL); *DFT answers with DFT.
 * Unlike IBM i the question goes to the console or session running RUNJOB
 * (there is no TOMSGQ), and the ID is not looked up in a message file.
 * Since 2026-12-14 other sessions run while the job waits, and one of them
 * may answer with RPYINQ (see "Waiting inquiries" above).
 */
/*
 * Waiting inquiries (2026-12-14): a SNDUSRMSG ... MSGRPY() that waits for
 * the operator is listed here, so that another session (a separate
 * session on port 2424, or the console when a session's job asks) can
 * answer it: WRKINQ lists them, RPYINQ n reply answers one. Only the job's
 * own profile or a security administrator sees and answers an inquiry. The
 * reply is checked against VALUES() when it is given, and the waiting job
 * takes it at its next look (console_read_reply_for). Kept in kernel
 * memory only; not saved with a session.
 */
#define INQUIRY_WAITING_MAX 4U
struct waiting_inquiry {
    uint32_t number;      /* 0: free */
    uint32_t session;     /* 0: the console, k: separate session k */
    uint32_t job;
    uint32_t user_id;     /* the job's profile */
    char message[64];
    char words[8][11];
    uint32_t word_count;
    char fallback[11];
    char reply[34];
    uint32_t reply_length;
    int replied;
    uint32_t replied_by;
};
static struct waiting_inquiry waiting_inquiries[INQUIRY_WAITING_MAX];
static uint32_t waiting_inquiry_next;
static uint32_t waiting_inquiry_answers; /* replies given from elsewhere */

static void inquiry_copy(char *to, const char *from, uint32_t capacity)
{
    uint32_t i = 0;
    for (; from[i] != '\0' && i + 1U < capacity; ++i) to[i] = from[i];
    to[i] = '\0';
}

/* Lists the job's inquiry; returns its slot, or -1 if the list is full. */
static int inquiry_wait_add(const char *message, char words[8][11], uint32_t word_count,
                            const char *fallback)
{
    for (uint32_t i = 0; i < INQUIRY_WAITING_MAX; ++i) {
        struct waiting_inquiry *w = &waiting_inquiries[i];
        if (w->number != 0) continue;
        if (++waiting_inquiry_next == 0) waiting_inquiry_next = 1;
        w->number = waiting_inquiry_next;
        w->session = session_current;
        w->job = script_job_number;
        w->user_id = script_job_user_id;
        inquiry_copy(w->message, message, sizeof(w->message));
        for (uint32_t k = 0; k < 8U; ++k)
            inquiry_copy(w->words[k], k < word_count ? words[k] : "", sizeof(w->words[k]));
        w->word_count = word_count;
        inquiry_copy(w->fallback, fallback, sizeof(w->fallback));
        w->replied = 0;
        w->reply_length = 0;
        return (int)i;
    }
    return -1;
}

static void inquiry_wait_remove(int slot)
{
    if (slot >= 0 && (uint32_t)slot < INQUIRY_WAITING_MAX)
        waiting_inquiries[slot].number = 0;
}

/* Drops the inquiries of a session that ended. */
static void inquiry_wait_drop_session(uint32_t session)
{
    for (uint32_t i = 0; i < INQUIRY_WAITING_MAX; ++i)
        if (waiting_inquiries[i].number != 0 && waiting_inquiries[i].session == session)
            waiting_inquiries[i].number = 0;
}

/* Has session k an inquiry with a reply to take? */
static int inquiry_reply_ready(uint32_t session)
{
    for (uint32_t i = 0; i < INQUIRY_WAITING_MAX; ++i)
        if (waiting_inquiries[i].number != 0 && waiting_inquiries[i].session == session &&
            waiting_inquiries[i].replied) return 1;
    return 0;
}

static int inquiry_take_reply(int slot, char *output, uint32_t capacity, uint32_t *length)
{
    struct waiting_inquiry *w = &waiting_inquiries[slot];
    if (w->number == 0 || !w->replied) return 0;
    w->replied = 0;
    uint32_t n = 0;
    for (; n < w->reply_length && n + 1U < capacity; ++n) output[n] = w->reply[n];
    output[n] = '\0';
    *length = n;
    console_write_text(output);
    console_write_text("  (reply from ");
    int index = profile_store_find_user(w->replied_by);
    console_write_text(index >= 0 ? profile_store_get((uint32_t)index)->name : "another profile");
    console_write_text(" in another session)\n");
    return 1;
}

static int inquiry_visible(const struct waiting_inquiry *w, uint32_t user_id)
{
    return w->number != 0 && (w->user_id == user_id || profile_store_is_admin(user_id));
}

/* WRKINQ: the inquiries waiting for a reply that this profile may answer. */
static void command_work_inquiries(uint32_t user_id)
{
    uint32_t shown = 0;
    for (uint32_t i = 0; i < INQUIRY_WAITING_MAX; ++i) {
        const struct waiting_inquiry *w = &waiting_inquiries[i];
        if (!inquiry_visible(w, user_id)) continue;
        if (shown++ == 0) console_write_text("Inquiries waiting for a reply:\n");
        console_write_text("  ");
        console_write_u32(w->number);
        console_write_text(") job ");
        console_write_u32(w->job);
        console_write_text(" of ");
        int index = profile_store_find_user(w->user_id);
        console_write_text(index >= 0 ? profile_store_get((uint32_t)index)->name : "?");
        if (w->session == 0) {
            console_write_text(", at the console");
        } else {
            console_write_text(", in session ");
            console_write_u32(w->session);
        }
        if (w->session == session_current) console_write_text(" (this one)");
        console_write_text(": ");
        console_write_text(w->message);
        console_write_text("\n");
        if (w->word_count != 0) {
            console_write_text("     Replies:");
            for (uint32_t k = 0; k < w->word_count; ++k) {
                console_write_text(" ");
                console_write_text(w->words[k]);
            }
            if (w->fallback[0] != '\0') {
                console_write_text("  Default: ");
                console_write_text(w->fallback);
            }
            console_write_text("\n");
        }
    }
    if (shown == 0) console_write_text("No inquiries are waiting for you.\n");
    else console_write_text("RPYINQ number reply answers one.\n");
}

static int inquiry_reply_allowed(char words[8][11], uint32_t word_count,
                                 const char *reply, uint32_t length);

/* RPYINQ number reply: answers a waiting inquiry from here. */
static void command_reply_inquiry(uint32_t user_id, const char *arguments)
{
    static const char usage[] = "Usage: RPYINQ number reply (WRKINQ lists the numbers)\n";
    uint32_t number = 0, digits = 0;
    while (*arguments == ' ') ++arguments;
    while (*arguments >= '0' && *arguments <= '9' && digits < 9U) {
        number = number * 10U + (uint32_t)(*arguments - '0');
        ++arguments;
        ++digits;
    }
    while (*arguments == ' ') ++arguments;
    char reply[34];
    uint32_t length = 0;
    while (arguments[length] != '\0' && length + 1U < sizeof(reply)) {
        reply[length] = script_upper(arguments[length]);
        ++length;
    }
    int too_long = arguments[length] != '\0';
    while (length != 0 && reply[length - 1U] == ' ') --length;
    reply[length] = '\0';
    if (digits == 0 || number == 0 || length == 0 || too_long) {
        console_failure(OPEN400I_MSG_INPUT, usage);
        return;
    }
    struct waiting_inquiry *w = 0;
    for (uint32_t i = 0; i < INQUIRY_WAITING_MAX && w == 0; ++i)
        if (waiting_inquiries[i].number == number) w = &waiting_inquiries[i];
    if (w == 0 || !inquiry_visible(w, user_id)) {
        console_failure(OPEN400I_MSG_NOTFOUND, "No such inquiry is waiting for you.\n");
        return;
    }
    if (w->replied) {
        console_failure(OPEN400I_MSG_INPUT, "That inquiry already has a reply on its way.\n");
        return;
    }
    if (!inquiry_reply_allowed(w->words, w->word_count, reply, length)) {
        console_failure(OPEN400I_MSG_INPUT, "Reply not valid; use one of the replies listed.\n");
        return;
    }
    for (uint32_t i = 0; i <= length; ++i) w->reply[i] = reply[i];
    w->reply_length = length;
    w->replied_by = user_id;
    w->replied = 1;
    ++waiting_inquiry_answers;
    console_write_text("Reply sent to job ");
    console_write_u32(w->job);
    console_write_text(".\n");
    command_completed = 1;
}

static int script_send_user_message(const char *arguments)
{
    static const char usage[] =
        "Usage: SNDUSRMSG MSG(text) [MSGID(abcnnnn)] [VALUES(a b ...)] [DFT(v)] [MSGRPY(&var)]\n";
    char raw[96], message[96], values[96], fallback[96];
    char file_raw[OPEN400I_OBJECT_NAME_BYTES + 2U], file[96];
    int got_file = script_keyword_value(arguments, "MSGF", file_raw, sizeof(file_raw));
    if (got_file == -1 && (script_keyword_value(arguments, "MSG", raw, sizeof(raw)) <= 0 ||
                           script_substitute(raw, message) != 0)) {
        console_write_text(usage);
        return SCRIPT_ERROR;
    }
    if (got_file != -1 && (got_file <= 0 || script_substitute(file_raw, file) != 0 ||
                           script_keyword_value(arguments, "MSG", raw, sizeof(raw)) != -1)) {
        console_write_text("MSGF() takes library/name, with MSGID() and without MSG().\n");
        return SCRIPT_ERROR;
    }
    values[0] = '\0';
    fallback[0] = '\0';
    int got = script_keyword_value(arguments, "VALUES", raw, sizeof(raw));
    if (got == 0 || got == -2 || (got > 0 && script_substitute(raw, values) != 0)) {
        console_write_text(usage);
        return SCRIPT_ERROR;
    }
    got = script_keyword_value(arguments, "DFT", raw, sizeof(raw));
    if (got == 0 || got == -2 || (got > 0 && script_substitute(raw, fallback) != 0)) {
        console_write_text(usage);
        return SCRIPT_ERROR;
    }
    char id[12];
    got = script_keyword_value(arguments, "MSGID", id, sizeof(id));
    if (got == -1) id[0] = '\0';
    else if (got <= 0 || !message_id_valid(id)) {
        console_write_text(usage);
        return SCRIPT_ERROR;
    }
    uint32_t file_severity = 0;
    if (got_file != -1) {
        char data[96];
        data[0] = '\0';
        got = script_keyword_value(arguments, "MSGDTA", raw, sizeof(raw));
        if (id[0] == '\0' || got == -2 || (got > 0 && script_substitute(raw, data) != 0)) {
            console_write_text("MSGF() needs MSGID(); MSGDTA() gives the words for &1 to &9.\n");
            return SCRIPT_ERROR;
        }
        if (!msgf_text(script_job_user_id, file, id, data, message, &file_severity))
            return SCRIPT_COMMAND_FAILED;
    }
    char variable[16];
    got = script_keyword_value(arguments, "MSGRPY", variable, sizeof(variable));
    int index = got >= 2 && variable[0] == '&'
        ? script_var_find(variable + 1, (uint32_t)got - 1U) : -1;
    if (got != -1 && index < 0) {
        console_failure(OPEN400I_MSG_INPUT, "MSGRPY() needs a declared variable.\n");
        return SCRIPT_ERROR;
    }
    if (got == -1 && (values[0] != '\0' || fallback[0] != '\0')) {
        console_write_text("VALUES() and DFT() need MSGRPY(&var).\n");
        return SCRIPT_ERROR;
    }
    /* Split VALUES into words, folded to uppercase. */
    char words[8][11];
    uint32_t word_count = 0;
    for (uint32_t i = 0; values[i] != '\0';) {
        while (values[i] == ' ') ++i;
        if (values[i] == '\0') break;
        uint32_t n = 0;
        while (values[i] != '\0' && values[i] != ' ') {
            if (n >= 10U || word_count >= 8U) {
                console_write_text("VALUES() takes up to 8 replies of up to 10 characters.\n");
                return SCRIPT_ERROR;
            }
            words[word_count][n++] = script_upper(values[i++]);
        }
        words[word_count++][n] = '\0';
    }
    for (uint32_t i = 0; fallback[i] != '\0'; ++i) fallback[i] = script_upper(fallback[i]);
    int fallback_listed = fallback[0] == '\0' || word_count == 0;
    for (uint32_t w = 0; w < word_count && !fallback_listed; ++w) {
        uint32_t n = 0;
        while (fallback[n] != '\0' && words[w][n] == fallback[n]) ++n;
        fallback_listed = fallback[n] == '\0' && words[w][n] == '\0';
    }
    if (!fallback_listed) {
        console_failure(OPEN400I_MSG_INPUT, "DFT() must be one of the VALUES().\n");
        return SCRIPT_ERROR;
    }
    char number[12];
    uint32_t number_length = script_format_integer((int32_t)script_job_number, number);
    console_write_text(got == -1 ? "Message " : "Inquiry ");
    if (id[0] != '\0') {
        console_write_text(id);
        console_write_text(" ");
    }
    if (got_file != -1) {
        console_write_text("(severity ");
        console_write_u32(file_severity);
        console_write_text(") ");
    }
    console_write_text("from job ");
    console_write_bytes(number, number_length);
    console_write_text(": ");
    console_write_text(message);
    console_write_text("\n");
    if (got == -1) return 0;
    if (word_count != 0) {
        console_write_text("  Replies:");
        for (uint32_t w = 0; w < word_count; ++w) {
            console_write_text(" ");
            console_write_text(words[w]);
        }
        console_write_text("\n");
    }
    if (fallback[0] != '\0') {
        console_write_text("  Default (empty reply): ");
        console_write_text(fallback);
        console_write_text("\n");
    }
    char automatic[11];
    uint32_t automatic_length = inquiry_automatic_reply(id, message, words, word_count,
                                                        fallback, automatic);
    /* script_store_keyword explains a reply that does not fit; then the
     * operator is asked after all. */
    if (automatic_length != 0 &&
        script_store_keyword(arguments, "MSGRPY", automatic, automatic_length) == 1)
        return 0;
    int listed = inquiry_wait_add(message, words, word_count, fallback);
    if (listed >= 0) {
        console_write_text("  Another session can answer: RPYINQ ");
        console_write_u32(waiting_inquiries[listed].number);
        console_write_text(" reply\n");
    }
    for (;;) {
        char reply[34];
        console_write_text("Reply: ");
        int wait_before = session_wait_ok;
        session_wait_ok = 1; /* other sessions run while the job waits */
        uint32_t length = console_read_reply_for(reply, sizeof(reply), listed);
        session_wait_ok = wait_before;
        for (uint32_t i = 0; i < length; ++i) reply[i] = script_upper(reply[i]);
        if (length == 0 && fallback[0] != '\0') {
            for (length = 0; fallback[length] != '\0' && length + 1U < sizeof(reply); ++length)
                reply[length] = fallback[length];
            reply[length] = '\0';
        }
        if (length == 0) {
            console_write_text("A reply is needed.\n");
            continue;
        }
        if (!inquiry_reply_allowed(words, word_count, reply, length)) {
            console_write_text("Reply not valid; use one of the replies listed.\n");
            continue;
        }
        /* script_store_keyword explains a reply that does not fit and asks again. */
        if (script_store_keyword(arguments, "MSGRPY", reply, length) == 1) {
            inquiry_wait_remove(listed);
            return 0;
        }
    }
}

/* ID of the last failure a MONMSG monitored in this script (0: none). */
static uint32_t script_last_message_id;
static int unmatched_monitor; /* a MONMSG MSGID() list missed this step */

/*
 * MONMSG [MSGID(OPNnnnn ...)] [EXEC(step)]: returns 1 when a MONMSG without
 * MSGID monitors message_id, 2 when its list holds the ID (OPN0000 holds
 * every ID), 0 when the list does not, or -1 on bad syntax. body gets the
 * EXEC step or "".
 */
static int script_monitor_match(const char *monitor, uint32_t message_id,
                                char body[96])
{
    body[0] = '\0';
    if (*monitor == '\0') return 1;
    char ids[64];
    int exec = script_keyword_value(monitor, "EXEC", body, 96U);
    int list = script_keyword_value(monitor, "MSGID", ids, sizeof(ids));
    if (exec == 0 || exec < -1 || list == 0 || list < -1 ||
        (exec == -1 && list == -1)) return -1;
    if (exec == -1) body[0] = '\0';
    if (list == -1) return 1;
    int found = 0;
    uint32_t count = 0;
    for (uint32_t at = 0; ids[at] != '\0';) {
        if (ids[at] == ' ') { ++at; continue; }
        if (script_upper(ids[at]) != 'O' || script_upper(ids[at + 1U]) != 'P' ||
            script_upper(ids[at + 2U]) != 'N') return -1;
        uint32_t id = 0;
        for (uint32_t d = 3; d < 7U; ++d) {
            char c = ids[at + d];
            if (c < '0' || c > '9') return -1;
            id = id * 10U + (uint32_t)(c - '0');
        }
        at += 7U;
        if (ids[at] != ' ' && ids[at] != '\0') return -1;
        if (++count > 8U) return -1;
        if (id == 0U || id == message_id) found = 1;
    }
    if (count == 0) return -1;
    return found ? 2 : 0;
}

/*
 * RCVMSG [MSGID(&name)] [SEV(&name)]: the ID of the last failure a MONMSG
 * monitored in this script (OPNnnnn, or an empty value if none) and its
 * severity (0 if none). A small cousin of CL's RCVMSG: no message text,
 * types or queues. Returns 1, or 0 after printing why.
 */
static int script_receive_message(const char *arguments)
{
    char id_text[7] = {0};
    uint32_t id_length = 0;
    if (script_last_message_id != 0) {
        message_id_format(script_last_message_id, id_text);
        id_length = 7U;
    }
    int stored = script_store_keyword(arguments, "MSGID", id_text, id_length);
    if (stored < 0) return 0;
    char severity[12];
    uint32_t severity_length = script_format_integer(
        script_last_message_id != 0 ? (int32_t)message_severity(script_last_message_id) : 0,
        severity);
    int severity_stored = script_store_keyword(arguments, "SEV", severity, severity_length);
    if (severity_stored < 0) return 0;
    if (stored == 0 && severity_stored == 0) {
        console_write_text("Usage: RCVMSG [MSGID(&name)] [SEV(&name)]\n");
        return 0;
    }
    return 1;
}

/*
 * RTVMSG MSGID(id) MSGF(library/name) [MSGDTA(words)] [MSG(&name)]
 * [SEV(&name)] (2026-12-11): a message description's text, with &1..&9
 * filled from MSGDTA, and its severity. A text longer than the variable is
 * an error, as for other values. Returns 0, or a SCRIPT_* stop reason.
 */
static int script_retrieve_message(const char *arguments)
{
    char raw[96], id[12], file[96], data[96];
    data[0] = '\0';
    int got_id = script_keyword_value(arguments, "MSGID", id, sizeof(id));
    int got_file = script_keyword_value(arguments, "MSGF", raw, sizeof(raw));
    /* An OPN ID without MSGF() is the system's (2026-12-13). */
    if (got_file == -1 && got_id > 0 && message_id_valid(id) &&
        id[0] == 'O' && id[1] == 'P' && id[2] == 'N') {
        for (uint32_t i = 0; i <= 7U; ++i) raw[i] = "*SYSTEM"[i];
        got_file = 7;
    }
    if (got_id <= 0 || !message_id_valid(id) || got_file <= 0 ||
        script_substitute(raw, file) != 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: RTVMSG MSGID(abcnnnn) [MSGF(library/name|*SYSTEM)] [MSGDTA(words)] [MSG(&name)] [SEV(&name)]\n");
        return SCRIPT_ERROR;
    }
    int got = script_keyword_value(arguments, "MSGDTA", raw, sizeof(raw));
    if (got == -2 || (got > 0 && script_substitute(raw, data) != 0)) return SCRIPT_ERROR;
    char text[96];
    uint32_t severity = 0;
    if (!msgf_text(script_job_user_id, file, id, data, text, &severity))
        return SCRIPT_COMMAND_FAILED;
    uint32_t text_length = 0;
    while (text[text_length] != '\0') ++text_length;
    if (script_store_keyword(arguments, "MSG", text, text_length) < 0) return SCRIPT_ERROR;
    char number[12];
    uint32_t number_length = script_format_integer((int32_t)severity, number);
    if (script_store_keyword(arguments, "SEV", number, number_length) < 0) return SCRIPT_ERROR;
    return 0;
}

/*
 * RTVJOBA [USER(&name)] [NBR(&name)]: copies the job's profile name and job
 * number into variables. A small cousin of CL's command of the same name:
 * only these two values, and the number is plain digits without zeros in
 * front. Returns 1 on success, 0 after printing why.
 */
static int script_retrieve_job(const char *arguments)
{
    char user[9];
    uint32_t user_length = 0;
    int index = profile_store_find_user(script_job_user_id);
    if (index >= 0) {
        const struct open400i_user_profile *profile =
            profile_store_get((uint32_t)index);
        while (user_length < sizeof(profile->name) - 1U &&
               profile->name[user_length] != '\0') {
            user[user_length] = profile->name[user_length];
            ++user_length;
        }
    }
    char number[12];
    uint32_t number_length = script_format_integer((int32_t)script_job_number, number);
    int stored_user = script_store_keyword(arguments, "USER", user, user_length);
    if (stored_user < 0) return 0;
    int stored_number = script_store_keyword(arguments, "NBR", number, number_length);
    if (stored_number < 0) return 0;
    if (stored_user == 0 && stored_number == 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: RTVJOBA USER(&name) NBR(&name)\n");
        return 0;
    }
    return 1;
}

/*
 * RTVTIME [DATE(&name)] [TIME(&name)]: copies the current UTC date
 * (YYYY-MM-DD) and time (HH:MM:SS) into *CHAR variables. Returns 1, or 0
 * after printing why.
 */
static int script_retrieve_time(const char *arguments)
{
    struct clock_time now;
    if (!clock_read(&now)) {
        console_write_text("Clock not available.\n");
        return 0;
    }
    char date[10], time[8];
    clock_format(&now, date, time);
    int stored_date = script_store_keyword(arguments, "DATE", date, sizeof(date));
    if (stored_date < 0) return 0;
    int stored_time = script_store_keyword(arguments, "TIME", time, sizeof(time));
    if (stored_time < 0) return 0;
    if (stored_date == 0 && stored_time == 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: RTVTIME DATE(&name) TIME(&name)\n");
        return 0;
    }
    return 1;
}

/*
 * DLYJOB DLY(seconds): waits 1-60 seconds of timebase before the next step.
 * The console waits too; under RUNJOB *ALL MAXACT(n) the other active jobs
 * run meanwhile. Returns 1, or 0 after printing why.
 */
static int script_delay(const char *arguments)
{
    char raw[8];
    int got = script_keyword_value(arguments, "DLY", raw, sizeof(raw));
    int32_t seconds = 0;
    if (got <= 0 || !script_parse_integer(raw, &seconds) ||
        seconds < 1 || seconds > 60) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: DLYJOB DLY(seconds), 1-60\n");
        return 0;
    }
    uint64_t start = console_timebase();
    uint64_t ticks = open400i_timebase_hz * (uint64_t)seconds;
    /* Other active jobs (RUNJOB *ALL MAXACT) run while this one waits. */
    while (console_timebase() - start < ticks) job_yield();
    return 1;
}

#define SCRIPT_GOTO 1
#define SCRIPT_STEP_LIMIT 256U
#define SCRIPT_LABEL_BYTES 11U

/*
 * A step may start with a label, "NAME: command" or "NAME:" alone, where
 * NAME is 1-10 of A-Z, 0-9, _ starting with a letter. Copies the upper-cased
 * label (or "") and returns the offset of the command after it.
 */
static uint32_t script_split_label(const char *line, char label[SCRIPT_LABEL_BYTES])
{
    label[0] = '\0';
    uint32_t n = 0;
    while (n < SCRIPT_LABEL_BYTES - 1U &&
           script_var_name_byte(script_upper(line[n]), n == 0)) ++n;
    if (n == 0 || line[n] != ':' || (line[n + 1U] != ' ' && line[n + 1U] != '\0'))
        return 0;
    for (uint32_t i = 0; i < n; ++i) label[i] = script_upper(line[i]);
    label[n] = '\0';
    uint32_t offset = n + 1U;
    while (line[offset] == ' ') ++offset;
    return offset;
}

/* Sets *position to the start of the first step labelled label. */
static int script_find_label(uint32_t length, const char *label, uint32_t *position)
{
    uint32_t scan = 0;
    for (;;) {
        uint32_t start = scan;
        char line[96];
        char found[SCRIPT_LABEL_BYTES];
        if (script_next_step(length, &scan, line) == 0) return 0;
        (void)script_split_label(line, found);
        if (found[0] != '\0' && command_equals(found, label)) {
            *position = start;
            return 1;
        }
    }
}

/* Reads one IF operand ('quoted' or a word); returns the rest or 0. */
static const char *script_operand(const char *text, char *out, uint32_t capacity)
{
    while (*text == ' ') ++text;
    uint32_t length = 0;
    if (*text == '\'') {
        ++text;
        while (*text != '\'') {
            if (*text == '\0' || length + 1U >= capacity) return 0;
            out[length++] = *text++;
        }
        ++text;
    } else {
        while (*text != ' ' && *text != '\0' && *text != ')') {
            if (length + 1U >= capacity) return 0;
            out[length++] = *text++;
        }
        if (length == 0) return 0;
    }
    out[length] = '\0';
    return text;
}

/*
 * One term: "left op right", "*NOT term", or a lone logical '1'/'0'.
 * In a comparison, both operands integers: numeric compare;
 * otherwise byte-wise text compare (exact case). Operators: *EQ *NE *GT *LT
 * *GE *LE, and = < > <= >= <>. Returns the rest of the text, or 0 if
 * malformed; *result is 1 or 0.
 */
static const char *script_comparison(const char *text, int *result)
{
    char left[40], op[8], right[40];
    const char *rest = script_operand(text, left, sizeof(left));
    if (rest == 0) return 0;
    /*
     * A lone '1' or '0' (typically a *LGL variable after substitution) is a
     * whole term when the condition ends or *AND or *OR follows.
     */
    const char *peek = rest;
    while (*peek == ' ') ++peek;
    char next[8];
    if (*peek == '\0' || *peek == ')' ||
        (script_operand(peek, next, sizeof(next)) != 0 &&
         (command_equals(next, "*AND") || command_equals(next, "*OR")))) {
        if (command_equals(left, "1")) *result = 1;
        else if (command_equals(left, "0")) *result = 0;
        else return 0;
        return rest;
    }
    if ((rest = script_operand(rest, op, sizeof(op))) == 0 ||
        (rest = script_operand(rest, right, sizeof(right))) == 0) return 0;
    int order;
    int32_t a = 0, b = 0;
    struct open400i_decimal x, y;
    if (script_parse_integer(left, &a) && script_parse_integer(right, &b)) {
        order = a < b ? -1 : a > b ? 1 : 0;
    } else if ((script_has_point(left) || script_has_point(right)) &&
               open400i_decimal_parse(left, &x) && open400i_decimal_parse(right, &y)) {
        /* Numbers with decimal places compare by value (2026-12-06). */
        order = open400i_decimal_compare(&x, &y);
    } else {
        uint32_t i = 0;
        while (left[i] != '\0' && left[i] == right[i]) ++i;
        order = (uint8_t)left[i] < (uint8_t)right[i] ? -1
              : (uint8_t)left[i] > (uint8_t)right[i] ? 1 : 0;
    }
    if (command_equals(op, "*EQ") || command_equals(op, "=")) *result = order == 0;
    else if (command_equals(op, "*NE") || command_equals(op, "<>")) *result = order != 0;
    else if (command_equals(op, "*GT") || command_equals(op, ">")) *result = order > 0;
    else if (command_equals(op, "*LT") || command_equals(op, "<")) *result = order < 0;
    else if (command_equals(op, "*GE") || command_equals(op, ">=")) *result = order >= 0;
    else if (command_equals(op, "*LE") || command_equals(op, "<=")) *result = order <= 0;
    else return 0;
    return rest;
}

/*
 * COND after substitution, parsed by recursive descent:
 *   or      := and { *OR and }
 *   and     := primary { *AND primary }
 *   primary := ( or ) | *NOT primary | term (see script_comparison)
 * *AND binds tighter than *OR. Returns the rest of the text or 0.
 */
static const char *script_condition_or(const char *text, int *result, uint32_t depth);

/* Is text at the word `word` (followed by a blank, '(' or the end)? */
static int script_at_word(const char *text, const char *word, uint32_t length)
{
    for (uint32_t i = 0; i < length; ++i)
        if (script_upper(text[i]) != word[i]) return 0;
    return text[length] == ' ' || text[length] == '(' || text[length] == '\0';
}

static const char *script_condition_primary(const char *text, int *result,
                                            uint32_t depth)
{
    while (*text == ' ') ++text;
    if (depth > 8U) return 0; /* nesting limit keeps the kernel stack small */
    if (*text == '(') {
        text = script_condition_or(text + 1, result, depth + 1U);
        if (text == 0) return 0;
        while (*text == ' ') ++text;
        return *text == ')' ? text + 1 : 0;
    }
    if (script_at_word(text, "*NOT", 4)) {
        text = script_condition_primary(text + 4, result, depth + 1U);
        if (text != 0) *result = !*result;
        return text;
    }
    return script_comparison(text, result);
}

static const char *script_condition_and(const char *text, int *result, uint32_t depth)
{
    text = script_condition_primary(text, result, depth);
    while (text != 0) {
        const char *peek = text;
        while (*peek == ' ') ++peek;
        if (!script_at_word(peek, "*AND", 4)) return text;
        int next = 0;
        text = script_condition_primary(peek + 4, &next, depth);
        *result = *result && next;
    }
    return 0;
}

static const char *script_condition_or(const char *text, int *result, uint32_t depth)
{
    text = script_condition_and(text, result, depth);
    while (text != 0) {
        const char *peek = text;
        while (*peek == ' ') ++peek;
        if (!script_at_word(peek, "*OR", 3)) return text;
        int next = 0;
        text = script_condition_and(peek + 3, &next, depth);
        *result = *result || next;
    }
    return 0;
}

/* Returns 1 true, 0 false, -1 malformed. */
static int script_condition(const char *condition)
{
    int result = 0;
    const char *rest = script_condition_or(condition, &result, 0);
    if (rest == 0) return -1;
    while (*rest == ' ') ++rest;
    return *rest == '\0' ? result : -1;
}

/*
 * IF ... THEN(DO) opens a block that ENDDO closes; ELSE CMD(step|DO) may
 * follow the IF step (single THEN) or the block's ENDDO. The executor keeps
 * no block stack: a taken branch simply runs on, and the ENDDO (or the step
 * after a single THEN) skips a following ELSE. Skipping a block counts
 * nested DO openers so inner IF/ELSE blocks are passed over intact.
 */
#define SCRIPT_IF_NONE 0
#define SCRIPT_IF_TRUE 1
#define SCRIPT_IF_FALSE 2
#define SCRIPT_IF_TRUE_DO 3
#define SCRIPT_IF_FALSE_DO 4
static int script_if_state;

/*
 * Open blocks, innermost last. A branch block (a taken IF THEN(DO) or ELSE
 * CMD(DO)) only needs popping at its ENDDO; a DOWHILE block remembers where
 * its DOWHILE step starts so ENDDO and ITERATE can go back and test the
 * condition again. GOTO forgets every open block (see script-language.md),
 * and an ENDDO with nothing open behaves as before (ends a branch).
 */
#define SCRIPT_BLOCK_MAX 8U
#define SCRIPT_BLOCK_BRANCH 0
#define SCRIPT_BLOCK_LOOP 1
#define SCRIPT_BLOCK_SELECT 2 /* start holds 1 once a WHEN has been taken */
static uint8_t script_block_kind[SCRIPT_BLOCK_MAX];
static uint32_t script_block_start[SCRIPT_BLOCK_MAX];
static uint32_t script_block_depth;

/*
 * Set by ENDDO and ITERATE just before going back to a loop's own step, so
 * that DOUNTIL tests its condition and DOFOR steps its variable instead of
 * starting over. Cleared once that step has run.
 */
static int script_loop_continue;

/* Loop-step results handed from script_execute() to the run loop. */
#define SCRIPT_LOOP_ENTER 2
#define SCRIPT_LOOP_SKIP 3
#define SCRIPT_LEAVE 4
#define SCRIPT_ITERATE 5
#define SCRIPT_RETURN 6 /* RETURN: end this script normally */

static int script_block_push(int kind, uint32_t start)
{
    if (script_block_depth >= SCRIPT_BLOCK_MAX) {
        console_write_text("Blocks nested more than 8 deep.\n");
        return 0;
    }
    script_block_kind[script_block_depth] = (uint8_t)kind;
    script_block_start[script_block_depth] = start;
    ++script_block_depth;
    return 1;
}

/* Index of the innermost open DOWHILE, or -1. */
static int script_innermost_loop(void)
{
    for (uint32_t i = script_block_depth; i != 0; --i)
        if (script_block_kind[i - 1U] == SCRIPT_BLOCK_LOOP) return (int)(i - 1U);
    return -1;
}

/* Does this command (label already removed) open a DO block? */
static int script_opens_block(const char *command)
{
    char body[96];
    const char *arguments;
    if (command_equals(command, "DO")) return 1;
    if (command_argument(command, "DOWHILE") != 0) return 1;
    if (command_argument(command, "DOUNTIL") != 0) return 1;
    if (command_argument(command, "DOFOR") != 0) return 1;
    if (command_equals(command, "SELECT")) return 1;
    if ((arguments = command_argument(command, "WHEN")) != 0)
        return script_keyword_value(arguments, "THEN", body, sizeof(body)) > 0 &&
               command_equals(body, "DO");
    if ((arguments = command_argument(command, "OTHERWISE")) != 0)
        return script_keyword_value(arguments, "CMD", body, sizeof(body)) > 0 &&
               command_equals(body, "DO");
    if ((arguments = command_argument(command, "IF")) != 0)
        return script_keyword_value(arguments, "THEN", body, sizeof(body)) > 0 &&
               command_equals(body, "DO");
    if ((arguments = command_argument(command, "ELSE")) != 0)
        return script_keyword_value(arguments, "CMD", body, sizeof(body)) > 0 &&
               command_equals(body, "DO");
    return 0;
}

/*
 * Moves *position past the ENDDO that closes `depth` already-opened blocks
 * (1 for the block just opened; more when LEAVE exits inner blocks too).
 */
static int script_skip_blocks(uint32_t length, uint32_t *position, uint32_t depth)
{
    char line[96];
    char label[SCRIPT_LABEL_BYTES];
    while (script_next_step(length, position, line) != 0) {
        const char *command = line + script_split_label(line, label);
        if (script_opens_block(command)) ++depth;
        else if ((command_equals(command, "ENDDO") ||
                  command_equals(command, "ENDSELECT")) && --depth == 0) {
            console_write_text("  (block skipped)\n");
            return 1;
        }
    }
    console_write_text("DO or SELECT without a matching ENDDO or ENDSELECT.\n");
    return 0;
}

static int script_skip_block(uint32_t length, uint32_t *position)
{
    return script_skip_blocks(length, position, 1);
}

/*
 * Consumes an ELSE that follows at *position, if any. With run set, the
 * branch is taken: ELSE CMD(DO) lets its block run, ELSE CMD(step) puts the
 * step into pending for the main loop. Otherwise the ELSE (and its block)
 * is skipped. Returns 0 if there was no ELSE, 1 if handled, 2 if an
 * ELSE CMD(DO) block was entered, -1 on error.
 */
static int script_else(uint32_t length, uint32_t *position, int run,
                       char pending[96])
{
    uint32_t after = *position;
    char next[96];
    char label[SCRIPT_LABEL_BYTES];
    if (script_next_step(length, &after, next) == 0) return 0;
    const char *arguments = command_argument(next + script_split_label(next, label),
                                             "ELSE");
    if (arguments == 0) return 0;
    console_write_text("> ");
    console_write_text(next);
    console_write_text(run ? "\n" : "\n  (else skipped)\n");
    *position = after;
    char body[96];
    if (script_keyword_value(arguments, "CMD", body, sizeof(body)) <= 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: ELSE CMD(step) or ELSE CMD(DO)\n");
        return -1;
    }
    if (command_equals(body, "DO")) {
        if (!run) return script_skip_block(length, position) ? 1 : -1;
        return 2;
    }
    if (run) {
        uint32_t n = 0;
        for (; body[n] != '\0'; ++n) pending[n] = body[n];
        pending[n] = '\0';
    }
    return 1;
}

/*
 * SELECT, WHEN, OTHERWISE and ENDSELECT, run from the step loop because they
 * work on the block stack. The first WHEN whose condition holds (or the
 * OTHERWISE, if none did) runs; later WHENs are not even evaluated. Returns
 * 0 when the step is fully handled, 1 with a THEN/CMD step copied into body
 * for the caller to run, or -1 after printing an error. A taken DO pushes a
 * branch entry, so its ENDDO pops back to the SELECT.
 */
static int script_select_step(const char *command, uint32_t length,
                              uint32_t *position, char body[96])
{
    const char *arguments;
    if (command_equals(command, "SELECT"))
        return script_block_push(SCRIPT_BLOCK_SELECT, 0) ? 0 : -1;
    int in_select = script_block_depth != 0 &&
        script_block_kind[script_block_depth - 1U] == SCRIPT_BLOCK_SELECT;
    if (command_equals(command, "ENDSELECT")) {
        if (!in_select) {
            console_write_text("ENDSELECT without SELECT.\n");
            return -1;
        }
        --script_block_depth;
        return 0;
    }
    int is_when = (arguments = command_argument(command, "WHEN")) != 0;
    if (!is_when) arguments = command_argument(command, "OTHERWISE");
    if (!in_select) {
        console_write_text(is_when ? "WHEN must be inside SELECT.\n"
                           : "OTHERWISE must be inside SELECT.\n");
        return -1;
    }
    if (script_keyword_value(arguments, is_when ? "THEN" : "CMD", body, 96) <= 0) {
        console_write_text(is_when ? "Usage: WHEN COND(c) THEN(step|DO)\n"
                           : "Usage: OTHERWISE CMD(step|DO)\n");
        return -1;
    }
    uint32_t *matched = &script_block_start[script_block_depth - 1U];
    int run = 0;
    if (*matched) {
        console_write_text("  (already matched)\n");
    } else if (!is_when) {
        run = 1;
    } else {
        char raw[96];
        char condition[96];
        if (script_keyword_value(arguments, "COND", raw, sizeof(raw)) < 0) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: WHEN COND(c) THEN(step|DO)\n");
            return -1;
        }
        if (script_substitute(raw, condition) != 0) return -1;
        run = script_condition(condition);
        if (run < 0) {
            console_write_text("Malformed COND; use a *EQ|*NE|*GT|*LT|*GE|*LE b, *NOT, *AND, *OR, ( ).\n");
            return -1;
        }
        console_write_text(run ? "  condition true\n" : "  condition false\n");
    }
    int is_do = command_equals(body, "DO");
    if (!run) return is_do && !script_skip_block(length, position) ? -1 : 0;
    *matched = 1;
    if (is_do) return script_block_push(SCRIPT_BLOCK_BRANCH, 0) ? 0 : -1;
    return 1;
}

/*
 * Runs one step's command (no label). Handles MONMSG (no-op here), DCL and
 * CHGVAR, IF COND(...) THEN(command), GOTO [CMDLBL(]label[)], and otherwise
 * substitutes variables and dispatches. Returns 0, SCRIPT_GOTO with the
 * target in label, SCRIPT_ERROR (reason printed), or a SCRIPT_* stop reason.
 */
static int script_execute(uint32_t user_id, const char *command,
                          const struct open400i_program_entry *programs,
                          uint32_t program_count,
                          char label[SCRIPT_LABEL_BYTES], int nested)
{
    /* A MONMSG that is reached as a step of its own monitored nothing. */
    if (command_argument(command, "MONMSG") != 0) return 0;
    if (command_equals(command, "LEAVE")) return SCRIPT_LEAVE;
    if (command_equals(command, "ITERATE")) return SCRIPT_ITERATE;
    if (command_equals(command, "RETURN")) return SCRIPT_RETURN;
    int variable_step = script_variable_step(command);
    if (variable_step != 0) return variable_step < 0 ? SCRIPT_ERROR : 0;
    const char *arguments;
    if ((arguments = command_argument(command, "RTVJOBA")) != 0)
        return script_retrieve_job(arguments) ? 0 : SCRIPT_ERROR;
    if ((arguments = command_argument(command, "DLYJOB")) != 0)
        return script_delay(arguments) ? 0 : SCRIPT_ERROR;
    if ((arguments = command_argument(command, "RTVTIME")) != 0)
        return script_retrieve_time(arguments) ? 0 : SCRIPT_ERROR;
    if ((arguments = command_argument(command, "RTVRCD")) != 0)
        return script_retrieve_record(user_id, arguments);
    if ((arguments = command_argument(command, "RLSRCD")) != 0)
        return script_release_record(user_id, arguments);
    if ((arguments = command_argument(command, "RCVDTAQ")) != 0)
        return script_receive_data_queue(user_id, arguments);
    if ((arguments = command_argument(command, "SNDUSRMSG")) != 0)
        return script_send_user_message(arguments);
    if ((arguments = command_argument(command, "RCVMSG")) != 0)
        return script_receive_message(arguments) ? 0 : SCRIPT_ERROR;
    if ((arguments = command_argument(command, "RTVMSG")) != 0)
        return script_retrieve_message(arguments);
    if ((arguments = command_argument(command, "CHGJOB")) != 0)
        return script_change_job(arguments) ? 0 : SCRIPT_ERROR;
    if ((arguments = command_argument(command, "SNDRCVF")) != 0)
        return script_screen(user_id, arguments, 1);
    if ((arguments = command_argument(command, "SNDF")) != 0)
        return script_screen(user_id, arguments, 0);
    if ((arguments = command_argument(command, "GOTO")) != 0) {
        char raw[16];
        int raw_length = script_keyword_value(arguments, "CMDLBL", raw, sizeof(raw));
        const char *target = raw;
        if (raw_length == -1) target = arguments;
        else if (raw_length < 0) target = "";
        uint32_t n = 0;
        while (n < SCRIPT_LABEL_BYTES - 1U &&
               script_var_name_byte(script_upper(target[n]), n == 0)) {
            label[n] = script_upper(target[n]);
            ++n;
        }
        label[n] = '\0';
        if (n == 0 || target[n] != '\0') {
            console_failure(OPEN400I_MSG_INPUT, "Usage: GOTO CMDLBL(label)\n");
            return SCRIPT_ERROR;
        }
        return SCRIPT_GOTO;
    }
    if ((arguments = command_argument(command, "DOUNTIL")) != 0) {
        char raw[96];
        char condition[96];
        if (nested || script_keyword_value(arguments, "COND", raw, sizeof(raw)) < 0) {
            console_write_text(nested ? "DOUNTIL must be a step of its own.\n"
                               : "Usage: DOUNTIL COND(c) ... ENDDO\n");
            return SCRIPT_ERROR;
        }
        /* The body always runs once; the condition is tested after each pass. */
        if (!script_loop_continue) {
            console_write_text("  first pass\n");
            return SCRIPT_LOOP_ENTER;
        }
        if (script_substitute(raw, condition) != 0) return SCRIPT_ERROR;
        int result = script_condition(condition);
        if (result < 0) {
            console_write_text("Malformed COND; use a *EQ|*NE|*GT|*LT|*GE|*LE b, *NOT, *AND, *OR, ( ).\n");
            return SCRIPT_ERROR;
        }
        console_write_text(result ? "  condition true: loop ends\n"
                           : "  condition false: loop again\n");
        return result ? SCRIPT_LOOP_SKIP : SCRIPT_LOOP_ENTER;
    }
    if ((arguments = command_argument(command, "DOFOR")) != 0) {
        /*
         * DOFOR VAR(&n) FROM(a) TO(b) [BY(c)]: &n (a *DEC variable) starts
         * at a and grows by c (default 1) after each pass; the body runs
         * while &n <= b (or >= b when c is negative). TO and BY are read
         * again on every pass.
         */
        char name[SCRIPT_VAR_NAME_BYTES];
        uint32_t name_length = nested ? 0 : script_var_argument(arguments, name);
        int index = name_length != 0 ? script_var_find(name, name_length) : -1;
        int32_t numbers[3] = {0, 0, 1};
        static const char keywords[3][5] = {"FROM", "TO", "BY"};
        int ok = index >= 0 && script_var_decimal[index] == 1 &&
                 script_var_scale[index] == 0;
        for (uint32_t k = 0; ok && k < 3U; ++k) {
            char raw[24];
            char text[96];
            int got = script_keyword_value(arguments, keywords[k], raw, sizeof(raw));
            if (got == -1 && k == 2U) break; /* BY is optional */
            ok = got > 0 && script_substitute(raw, text) == 0 &&
                 script_parse_integer(text, &numbers[k]);
        }
        if (!ok || numbers[2] == 0) {
            console_write_text(nested ? "DOFOR must be a step of its own.\n"
                : "Usage: DOFOR VAR(&dec) FROM(a) TO(b) [BY(c), not 0]\n");
            return SCRIPT_ERROR;
        }
        int32_t value = numbers[0];
        if (script_loop_continue) {
            int32_t current = 0;
            (void)script_parse_integer(script_var_values[index], &current);
            value = current + numbers[2];
        }
        int32_t bound = 1;
        for (uint32_t d = 0; d < script_var_limits[index]; ++d) bound *= 10;
        if (value >= bound || value <= -bound) {
            console_write_text("Result has more digits than LEN.\n");
            return SCRIPT_ERROR;
        }
        script_var_lengths[index] = script_format_integer(value, script_var_values[index]);
        int run = numbers[2] > 0 ? value <= numbers[1] : value >= numbers[1];
        console_write_text("  &");
        console_write_text(name);
        console_write_text(" = ");
        console_write_text(script_var_values[index]);
        console_write_text(run ? "\n" : ": loop ends\n");
        return run ? SCRIPT_LOOP_ENTER : SCRIPT_LOOP_SKIP;
    }
    if ((arguments = command_argument(command, "DOWHILE")) != 0) {
        char raw[96];
        char condition[96];
        if (nested || script_keyword_value(arguments, "COND", raw, sizeof(raw)) < 0) {
            console_write_text(nested ? "DOWHILE must be a step of its own.\n"
                               : "Usage: DOWHILE COND(a *LT b) ... ENDDO\n");
            return SCRIPT_ERROR;
        }
        if (script_substitute(raw, condition) != 0) return SCRIPT_ERROR;
        int result = script_condition(condition);
        if (result < 0) {
            console_write_text("Malformed COND; use a *EQ|*NE|*GT|*LT|*GE|*LE b, *NOT, *AND, *OR, ( ).\n");
            return SCRIPT_ERROR;
        }
        console_write_text(result ? "  condition true\n" : "  condition false\n");
        return result ? SCRIPT_LOOP_ENTER : SCRIPT_LOOP_SKIP;
    }
    if ((arguments = command_argument(command, "IF")) != 0) {
        char raw[96];
        char condition[96];
        char then_command[96];
        if (nested ||
            script_keyword_value(arguments, "COND", raw, sizeof(raw)) < 0 ||
            script_keyword_value(arguments, "THEN", then_command,
                                 sizeof(then_command)) <= 0) {
            console_write_text(nested ? "IF cannot be nested.\n"
                               : "Usage: IF COND(a *EQ|*NE b) THEN(command)\n");
            return SCRIPT_ERROR;
        }
        if (script_substitute(raw, condition) != 0) return SCRIPT_ERROR;
        int result = script_condition(condition);
        if (result < 0) {
            console_write_text("Malformed COND; use a *EQ|*NE|*GT|*LT|*GE|*LE b, *NOT, *AND, *OR, ( ).\n");
            return SCRIPT_ERROR;
        }
        console_write_text(result ? "  condition true\n" : "  condition false\n");
        if (command_equals(then_command, "DO")) {
            script_if_state = result ? SCRIPT_IF_TRUE_DO : SCRIPT_IF_FALSE_DO;
            return 0;
        }
        script_if_state = result ? SCRIPT_IF_TRUE : SCRIPT_IF_FALSE;
        if (!result) return 0;
        return script_execute(user_id, then_command, programs, program_count,
                              label, 1);
    }
    /* CALL SCRIPT needs the raw text: PARM(&name) passes the variable itself. */
    if ((arguments = command_argument(command, "CALL SCRIPT")) != 0)
        return script_call_script(user_id, arguments, programs, program_count);
    char expanded[96];
    if (script_substitute(command, expanded) != 0) return SCRIPT_ERROR;
    if (!command_equals(expanded, command)) {
        console_write_text("  = ");
        console_write_text(expanded);
        console_write_text("\n");
    }
    return script_dispatch(user_id, expanded, programs, program_count);
}

/*
 * Runs the script in script_buffer (length bytes) step by step with fresh
 * variables and blocks, until it ends or stops. Returns the exit status
 * (0 when it ran to the end) and adds to *commands and *monitored; sets
 * *cleanup_failed when a program step could not be cleaned up. Used for
 * the job's own script and, one level down, for CALL SCRIPT.
 */
static uint32_t script_run_body(uint32_t user_id, int length,
                                const struct open400i_program_entry *programs,
                                uint32_t program_count, uint32_t *commands_out,
                                uint32_t *monitored_out, int *cleanup_out)
{
    uint32_t exit_status = 0;
    uint32_t commands = 0;
    uint32_t position = 0;
    int cleanup_failed = 0;
    uint32_t monitored = 0;
    uint32_t executed = 0;
    script_var_count = 0;
    script_block_depth = 0;
    script_last_message_id = 0;
    script_loop_continue = 0;
    script_if_state = SCRIPT_IF_NONE;
    for (uint32_t i = 0; i < script_preset_count && i < 4U; ++i) {
        script_var_names[i][0] = 'P';
        script_var_names[i][1] = (char)('1' + i);
        script_var_names[i][2] = '\0';
        for (uint32_t n = 0; n <= script_preset_length[i]; ++n)
            script_var_values[i][n] = script_preset_value[i][n];
        script_var_lengths[i] = script_preset_length[i];
        script_var_limits[i] = script_preset_limit[i];
        script_var_decimal[i] = script_preset_decimal[i];
        script_var_scale[i] = script_preset_scale[i];
        script_var_count = i + 1U;
    }
    char pending[96];
    pending[0] = '\0';
    int pending_is_exec = 0;
    while (exit_status == 0) {
        char line[96];
        char label[SCRIPT_LABEL_BYTES];
        const char *command = line;
        uint32_t step_start = position;
        /* Between steps, other active jobs (RUNJOB *ALL MAXACT) take a
         * turn; nothing happens outside such a run or in a called script. */
        job_yield();
        if (pending[0] != '\0') {
            /* The single step of a taken ELSE CMD(step). */
            uint32_t n = 0;
            for (; pending[n] != '\0'; ++n) line[n] = pending[n];
            line[n] = '\0';
            pending[0] = '\0';
            console_write_text(pending_is_exec ? "  exec: " : "  else: ");
            pending_is_exec = 0;
            console_write_text(line);
            console_write_text("\n");
        } else {
            if (script_next_step((uint32_t)length, &position, line) == 0) break;
            console_write_text("> ");
            console_write_text(line);
            console_write_text("\n");
            command = line + script_split_label(line, label);
        }
        if (++executed > SCRIPT_STEP_LIMIT) {
            console_write_text("Step limit (256) reached; job stopped.\n");
            exit_status = 5;
            break;
        }
        if (*command == '\0') continue; /* a label on its own */
        int nested_step = 0;
        char select_body[96];
        if (command_equals(command, "SELECT") || command_equals(command, "ENDSELECT") ||
            command_argument(command, "WHEN") != 0 ||
            command_argument(command, "OTHERWISE") != 0) {
            int selected = script_select_step(command, (uint32_t)length, &position,
                                              select_body);
            if (selected < 0) {
                console_write_text("Script error; job stopped.\n");
                exit_status = 4;
                break;
            }
            if (selected == 0) {
                ++commands;
                continue;
            }
            /* Run the WHEN/OTHERWISE step like the THEN of an IF. */
            command = select_body;
            nested_step = 1;
        }
        if (command_equals(command, "ENDDO")) {
            if (script_block_depth != 0 &&
                script_block_kind[script_block_depth - 1U] == SCRIPT_BLOCK_SELECT) {
                console_write_text("ENDDO cannot close a SELECT; use ENDSELECT.\n");
                console_write_text("Script error; job stopped.\n");
                exit_status = 4;
                break;
            }
            if (script_block_depth != 0 &&
                script_block_kind[--script_block_depth] == SCRIPT_BLOCK_LOOP) {
                /* Back to the loop's own step, which decides whether to go on. */
                position = script_block_start[script_block_depth];
                script_loop_continue = 1;
                ++commands;
                continue;
            }
            /* End of a branch that ran: skip a following ELSE. */
            if (script_else((uint32_t)length, &position, 0, pending) < 0) {
                console_write_text("Script error; job stopped.\n");
                exit_status = 4;
                break;
            }
            ++commands;
            continue;
        }
        if (command_argument(command, "ELSE") != 0 || command_equals(command, "DO")) {
            console_write_text(command_equals(command, "DO")
                ? "DO must be THEN(DO) or ELSE CMD(DO).\n"
                : "ELSE must follow an IF step or its ENDDO.\n");
            console_write_text("Script error; job stopped.\n");
            exit_status = 4;
            break;
        }
        script_if_state = SCRIPT_IF_NONE;
        failure_message_id = 0;
        int step = script_execute(user_id, command, programs, program_count,
                                  label, nested_step);
        script_loop_continue = 0;
        unmatched_monitor = 0;
        if (step == SCRIPT_CALL_FAILED || step == SCRIPT_COMMAND_FAILED) {
            uint32_t message_id = failure_message_id != 0 ? failure_message_id
                : step == SCRIPT_CALL_FAILED ? OPEN400I_MSG_CALL : OPEN400I_MSG_FAILED;
            /* The MONMSG steps right after the failing step are tried in
             * order; the first whose MSGID list holds the failure's ID (or
             * that has none) monitors it, and the rest are skipped. */
            char body[96];
            int matched = 0, bad = 0;
            uint32_t scan = position;
            for (;;) {
                uint32_t after = scan;
                char next[96];
                if (script_next_step((uint32_t)length, &after, next) == 0) break;
                const char *monitor = command_argument(next, "MONMSG");
                if (monitor == 0) break;
                if (!matched) {
                    console_write_text("> ");
                    console_write_text(next);
                    console_write_text("\n");
                    int match = script_monitor_match(monitor, message_id, body);
                    if (match < 0) { bad = 1; break; }
                    if (match == 0) unmatched_monitor = 1;
                    else matched = match;
                }
                scan = after;
                ++commands;
            }
            if (bad) {
                console_write_text("Usage: MONMSG [MSGID(OPNnnnn ...)] [EXEC(step)]\n");
                step = SCRIPT_ERROR;
            } else if (matched) {
                char id_text[7];
                message_id_format(message_id, id_text);
                if (matched == 2) {
                    console_write_text("Message ");
                    console_write_bytes(id_text, 7);
                    console_write_text(" monitored; job continues.\n");
                } else {
                    console_write_text(step == SCRIPT_CALL_FAILED
                        ? "CALL failure monitored; job continues.\n"
                        : "Command failure monitored; job continues.\n");
                }
                script_last_message_id = message_id;
                position = scan;
                ++monitored;
                step = 0;
                if (body[0] != '\0') {
                    uint32_t n = 0;
                    for (; body[n] != '\0'; ++n) pending[n] = body[n];
                    pending[n] = '\0';
                    pending_is_exec = 1;
                }
            } else {
                if (unmatched_monitor) {
                    char id_text[7];
                    message_id_format(message_id, id_text);
                    console_write_text("Message ");
                    console_write_bytes(id_text, 7);
                    console_write_text(" not monitored.\n");
                }
                /* A command failure goes on past MONMSG steps that did not
                 * match, unless it reaches CHGJOB ENDSEV(); a CALL failure
                 * stops the job below. */
                position = scan;
                if (step == SCRIPT_COMMAND_FAILED) {
                    uint32_t severity = message_severity(message_id);
                    if (severity >= script_end_severity) {
                        char id_text[7];
                        message_id_format(message_id, id_text);
                        console_write_text("Message ");
                        console_write_bytes(id_text, 7);
                        console_write_text(" (severity ");
                        console_write_u32(severity);
                        console_write_text(") reached ENDSEV(");
                        console_write_u32(script_end_severity);
                        console_write_text("); job ended.\n");
                        script_last_message_id = message_id;
                        step = SCRIPT_ENDSEV_REACHED;
                    } else {
                        step = 0;
                    }
                }
            }
        }
        if (step == 0 && script_if_state == SCRIPT_IF_TRUE_DO &&
            !script_block_push(SCRIPT_BLOCK_BRANCH, 0))
            step = SCRIPT_ERROR;
        if (step == 0 && script_if_state != SCRIPT_IF_NONE &&
            script_if_state != SCRIPT_IF_TRUE_DO) {
            int handled = 1;
            if (script_if_state == SCRIPT_IF_FALSE_DO)
                handled = script_skip_block((uint32_t)length, &position);
            if (handled) {
                int taken = script_else((uint32_t)length, &position,
                                        script_if_state != SCRIPT_IF_TRUE,
                                        pending);
                handled = taken >= 0 &&
                    (taken != 2 || script_block_push(SCRIPT_BLOCK_BRANCH, 0));
            }
            if (!handled) step = SCRIPT_ERROR;
        }
        if (step == SCRIPT_RETURN) {
            /* Ends a called script (back to the caller) or the job, status 0. */
            console_write_text("RETURN: script ends here.\n");
            ++commands;
            break;
        }
        if (step == SCRIPT_LOOP_ENTER) {
            step = script_block_push(SCRIPT_BLOCK_LOOP, step_start) ? 0 : SCRIPT_ERROR;
        } else if (step == SCRIPT_LOOP_SKIP) {
            step = script_skip_block((uint32_t)length, &position) ? 0 : SCRIPT_ERROR;
        } else if (step == SCRIPT_LEAVE || step == SCRIPT_ITERATE) {
            int loop = script_innermost_loop();
            if (loop < 0) {
                console_write_text(step == SCRIPT_LEAVE ? "LEAVE outside a DOWHILE loop.\n"
                                   : "ITERATE outside a DOWHILE loop.\n");
                step = SCRIPT_ERROR;
            } else if (step == SCRIPT_ITERATE) {
                position = script_block_start[loop];
                script_loop_continue = 1;
                script_block_depth = (uint32_t)loop;
                ++commands;
                continue;
            } else {
                /* Skip to the loop's ENDDO, closing any blocks inside it. */
                uint32_t open = script_block_depth - (uint32_t)loop;
                script_block_depth = (uint32_t)loop;
                step = script_skip_blocks((uint32_t)length, &position, open)
                    ? 0 : SCRIPT_ERROR;
            }
        }
        if (step == SCRIPT_GOTO) {
            script_block_depth = 0; /* GOTO leaves every open block. */
            if (!script_find_label((uint32_t)length, label, &position)) {
                console_write_text("Label not found: ");
                console_write_text(label);
                console_write_text("\nScript error; job stopped.\n");
                exit_status = 4;
                break;
            }
            ++commands;
            continue;
        }
        if (step == SCRIPT_ERROR) {
            console_write_text("Script error; job stopped.\n");
            exit_status = 4;
            break;
        }
        if (step == SCRIPT_NOT_ALLOWED) {
            console_write_text("Command not allowed in a script; job stopped.\n");
            exit_status = 1;
            break;
        }
        if (step != 0) {
            if (step == SCRIPT_CALL_FAILED)
                console_write_text(unmatched_monitor
                    ? "Job stopped (no matching MONMSG after the CALL).\n"
                    : "Job stopped (no MONMSG after the CALL).\n");
            exit_status = step == SCRIPT_ENDSEV_REACHED ? 5 : 3;
            if (step == SCRIPT_CLEANUP_FAILED) cleanup_failed = 1;
            break;
        }
        ++commands;
    }
    *commands_out += commands;
    *monitored_out += monitored;
    if (cleanup_failed) *cleanup_out = 1;
    return exit_status;
}

/*
 * CALL SCRIPT library/name inside a script: runs another script object to
 * its end, with its own variables, blocks and 256-step limit, then carries
 * on with the caller exactly where it was. One level only: a called script
 * cannot CALL SCRIPT again. A called script that stops (status not 0)
 * fails the CALL, which MONMSG can monitor.
 */
static int script_call_script(uint32_t user_id, const char *arguments,
                              const struct open400i_program_entry *programs,
                              uint32_t program_count)
{
    static const char usage[] =
        "Usage: CALL SCRIPT library/name [PARM(value ...)], up to 4 values\n";
    while (*arguments == ' ') ++arguments;
    /* The name may use variables; PARM is parsed from the raw text. */
    char raw_name[96];
    uint32_t raw_length = 0;
    while (arguments[raw_length] != '\0' && arguments[raw_length] != ' ' &&
           raw_length + 1U < sizeof(raw_name)) {
        raw_name[raw_length] = arguments[raw_length];
        ++raw_length;
    }
    raw_name[raw_length] = '\0';
    const char *rest = arguments + raw_length;
    while (*rest == ' ') ++rest;
    char expanded_name[96];
    if (raw_length == 0 || script_substitute(raw_name, expanded_name) != 0) {
        console_write_text(usage);
        return SCRIPT_CALL_FAILED;
    }
    uint32_t name_length = 0;
    while (expanded_name[name_length] != '\0') ++name_length;
    if (name_length >= OPEN400I_PROGRAM_NAME_BYTES) {
        console_write_text(usage);
        return SCRIPT_CALL_FAILED;
    }

    /*
     * PARM values become &P1..&P4 in the called script. A plain &name is
     * passed by reference: &Pn gets its type and length, and its final
     * value is copied back when the called script ends normally. Quoted
     * text and other words are *CHAR LEN(32) copies.
     */
    uint32_t parm_count = 0;
    int parm_source[4] = {-1, -1, -1, -1};
    if (*rest != '\0') {
        char list[96];
        int got = script_keyword_value(rest, "PARM", list, sizeof(list));
        int whole_quoted = script_value_was_quoted;
        const char *after = rest;
        while (*after != '\0' && *after != '(') ++after;
        int depth = 0, quoted = 0;
        for (; *after != '\0'; ++after) {
            if (*after == '\'') quoted = !quoted;
            else if (!quoted && *after == '(') ++depth;
            else if (!quoted && *after == ')' && --depth == 0) { ++after; break; }
        }
        while (*after == ' ') ++after;
        if (got < 0 || script_upper(rest[0]) != 'P' || *after != '\0') {
            console_write_text(usage);
            return SCRIPT_CALL_FAILED;
        }
        const char *item = list;
        for (;;) {
            if (!whole_quoted) while (*item == ' ') ++item;
            if (*item == '\0') break;
            if (parm_count == 4U) {
                console_write_text(usage);
                return SCRIPT_CALL_FAILED;
            }
            char text[96];
            uint32_t text_length = 0;
            uint32_t index = parm_count;
            script_preset_decimal[index] = 0;
            script_preset_scale[index] = 0;
            script_preset_limit[index] = SCRIPT_VAR_VALUE_BYTES - 1U;
            if (whole_quoted) {
                while (*item != '\0') text[text_length++] = *item++;
            } else if (*item == '\'') {
                ++item;
                for (;;) {
                    if (*item == '\0') {
                        console_write_text("Unterminated quoted text.\n");
                        return SCRIPT_CALL_FAILED;
                    }
                    if (*item == '\'') {
                        if (item[1] != '\'') { ++item; break; }
                        ++item;
                    }
                    if (text_length + 1U >= sizeof(text)) break;
                    text[text_length++] = *item++;
                }
            } else {
                char word[96];
                uint32_t word_length = 0;
                while (*item != ' ' && *item != '\0' && word_length + 1U < sizeof(word))
                    word[word_length++] = *item++;
                word[word_length] = '\0';
                int source = -1;
                if (word[0] == '&') {
                    uint32_t n = 1;
                    while (script_var_name_byte(script_upper(word[n]), n == 1)) ++n;
                    if (n == word_length && n > 1 && n - 1U < SCRIPT_VAR_NAME_BYTES)
                        source = script_var_find(word + 1, n - 1U);
                }
                if (source >= 0) {
                    parm_source[index] = source;
                    script_preset_decimal[index] = script_var_decimal[source];
                    script_preset_scale[index] = script_var_scale[source];
                    script_preset_limit[index] = script_var_limits[source];
                    for (; text_length < script_var_lengths[source]; ++text_length)
                        text[text_length] = script_var_values[source][text_length];
                } else {
                    if (script_substitute(word, text) != 0) return SCRIPT_CALL_FAILED;
                    while (text[text_length] != '\0') ++text_length;
                }
            }
            if (text_length > script_preset_limit[index]) {
                console_failure(OPEN400I_MSG_TOOLONG, "A PARM value is longer than 32 characters.\n");
                return SCRIPT_CALL_FAILED;
            }
            for (uint32_t n = 0; n < text_length; ++n) script_preset_value[index][n] = text[n];
            script_preset_value[index][text_length] = '\0';
            script_preset_length[index] = text_length;
            ++parm_count;
            if (whole_quoted) break;
        }
    }
    if (script_call_depth != 0) {
        console_write_text("A called script cannot CALL SCRIPT again.\n");
        return SCRIPT_CALL_FAILED;
    }
    char name[OPEN400I_PROGRAM_NAME_BYTES];
    for (uint32_t i = 0; i < name_length; ++i) {
        char c = expanded_name[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        name[i] = c;
    }
    name[name_length] = '\0';

    /* Keep the caller's script, variables and blocks aside. */
    static uint8_t saved_buffer[SCRIPT_MAX_BYTES + 1U];
    static char saved_names[SCRIPT_VAR_MAX][SCRIPT_VAR_NAME_BYTES];
    static char saved_values[SCRIPT_VAR_MAX][SCRIPT_VAR_VALUE_BYTES];
    static uint32_t saved_lengths[SCRIPT_VAR_MAX];
    static uint32_t saved_limits[SCRIPT_VAR_MAX];
    static uint8_t saved_decimal[SCRIPT_VAR_MAX];
    static uint8_t saved_scale[SCRIPT_VAR_MAX];
    static uint8_t saved_block_kind[SCRIPT_BLOCK_MAX];
    static uint32_t saved_block_start[SCRIPT_BLOCK_MAX];
    for (uint32_t i = 0; i < sizeof(saved_buffer); ++i) saved_buffer[i] = script_buffer[i];
    for (uint32_t v = 0; v < SCRIPT_VAR_MAX; ++v) {
        for (uint32_t i = 0; i < SCRIPT_VAR_NAME_BYTES; ++i)
            saved_names[v][i] = script_var_names[v][i];
        for (uint32_t i = 0; i < SCRIPT_VAR_VALUE_BYTES; ++i)
            saved_values[v][i] = script_var_values[v][i];
        saved_lengths[v] = script_var_lengths[v];
        saved_limits[v] = script_var_limits[v];
        saved_decimal[v] = script_var_decimal[v];
        saved_scale[v] = script_var_scale[v];
    }
    for (uint32_t b = 0; b < SCRIPT_BLOCK_MAX; ++b) {
        saved_block_kind[b] = script_block_kind[b];
        saved_block_start[b] = script_block_start[b];
    }
    uint32_t saved_var_count = script_var_count;
    uint32_t saved_block_depth = script_block_depth;
    uint32_t saved_last_message_id = script_last_message_id;
    int saved_loop_continue = script_loop_continue;
    int saved_if_state = script_if_state;

    int result = SCRIPT_CALL_FAILED;
    int length = object_store_get_as(user_id, name, name_length, script_buffer,
                                     SCRIPT_MAX_BYTES);
    if (length < 0) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Script object not found, not readable, or larger than 1024 bytes.\n");
    } else {
        script_buffer[length] = '\0';
        console_write_text("Calling script ");
        console_write_text(name);
        console_write_text("\n");
        uint32_t commands = 0, monitored = 0;
        int cleanup_failed = 0;
        script_call_depth = 1;
        script_preset_count = parm_count;
        uint32_t status = script_run_body(user_id, length, programs, program_count,
                                          &commands, &monitored, &cleanup_failed);
        script_preset_count = 0;
        script_call_depth = 0;
        /* &P1..&Pn are the called script's first variables; keep their ends. */
        for (uint32_t i = 0; i < parm_count; ++i) {
            script_preset_length[i] = script_var_lengths[i];
            for (uint32_t n = 0; n <= script_var_lengths[i]; ++n)
                script_preset_value[i][n] = script_var_values[i][n];
        }
        if (status != 0) parm_count = 0; /* nothing comes back from a stop */
        console_write_text("Called script ");
        console_write_text(name);
        console_write_text(" ended, status 0x");
        console_write_hex32(status);
        console_write_text(", ");
        console_write_u32(commands);
        console_write_text(" command(s) run.\n");
        result = cleanup_failed ? SCRIPT_CLEANUP_FAILED
               : status == 0 ? 0 : SCRIPT_CALL_FAILED;
        /* The called script's own failures stay inside it. */
        if (result == SCRIPT_CALL_FAILED) failure_message_id = OPEN400I_MSG_CALL;
    }
    script_last_message_id = saved_last_message_id;

    for (uint32_t i = 0; i < sizeof(saved_buffer); ++i) script_buffer[i] = saved_buffer[i];
    for (uint32_t v = 0; v < SCRIPT_VAR_MAX; ++v) {
        for (uint32_t i = 0; i < SCRIPT_VAR_NAME_BYTES; ++i)
            script_var_names[v][i] = saved_names[v][i];
        for (uint32_t i = 0; i < SCRIPT_VAR_VALUE_BYTES; ++i)
            script_var_values[v][i] = saved_values[v][i];
        script_var_lengths[v] = saved_lengths[v];
        script_var_limits[v] = saved_limits[v];
        script_var_decimal[v] = saved_decimal[v];
        script_var_scale[v] = saved_scale[v];
    }
    for (uint32_t b = 0; b < SCRIPT_BLOCK_MAX; ++b) {
        script_block_kind[b] = saved_block_kind[b];
        script_block_start[b] = saved_block_start[b];
    }
    script_var_count = saved_var_count;
    script_block_depth = saved_block_depth;
    script_loop_continue = saved_loop_continue;
    script_if_state = saved_if_state;
    if (result == 0) {
        for (uint32_t i = 0; i < parm_count; ++i) {
            int target = parm_source[i];
            if (target < 0) continue;
            for (uint32_t n = 0; n <= script_preset_length[i]; ++n)
                script_var_values[target][n] = script_preset_value[i][n];
            script_var_lengths[target] = script_preset_length[i];
        }
    }
    return result;
}

static int script_job_run(uint32_t user_id, uint32_t job_id,
                          const char *queued_name,
                          const struct open400i_program_entry *programs,
                          uint32_t program_count)
{
    /* A copy: the queue entry the name came from can be reloaded while the
     * job runs (a compile step reads the job queue), and the job log and
     * completion message must still name this script. */
    char script_name[OPEN400I_PROGRAM_NAME_BYTES + 1U];
    uint32_t name_length = 0;
    while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
           queued_name[name_length] != '\0') {
        script_name[name_length] = queued_name[name_length];
        ++name_length;
    }
    script_name[name_length] = '\0';
    console_write_text("Running queued job ");
    console_write_u32(job_id);
    console_write_text(" (script ");
    console_write_bytes(script_name, name_length);
    console_write_text(")\n");

    console_capture_length = 0;
    console_capture_truncated = 0;
    console_capture_active = 1;
    uint32_t exit_status = 0;
    script_job_user_id = user_id;
    script_job_number = job_id;
    script_inquiry_mode = INQUIRY_REQUIRED;
    script_end_severity = SCRIPT_ENDSEV_NONE;
    uint64_t job_start = console_timebase();
    /* Read with the job's own authority: a script you cannot read won't run. */
    int length = object_store_get_as(user_id, script_name, name_length,
                                     script_buffer, SCRIPT_MAX_BYTES);
    if (length < 0) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Script object not found, not readable, or larger than 1024 bytes.\n");
        exit_status = 2;
        length = 0;
    }
    script_buffer[length] = '\0';
    uint32_t commands = 0;
    uint32_t monitored = 0;
    int cleanup_failed = 0;
    script_call_depth = 0;
    if (exit_status == 0)
        exit_status = script_run_body(user_id, length, programs, program_count,
                                      &commands, &monitored, &cleanup_failed);
    sql_session_end(job_id); /* an open SQL transaction ends with the job */
    record_lock_release_job(job_id); /* and so do its record locks */
    console_write_u32(commands);
    console_write_text(" command(s) run.\n");
    console_write_elapsed(job_start); /* captured, so DSPJOB shows it too */
    if (monitored != 0) {
        console_write_u32(monitored);
        console_write_text(" monitored failure(s).\n");
    }
    console_capture_active = 0;

    int log_saved = job_log_save_record(user_id, job_id, script_name, 0,
        exit_status, JOB_LOG_FLAG_EXIT_VALID | JOB_LOG_FLAG_SCRIPT |
        (console_capture_truncated ? JOB_LOG_FLAG_TRUNCATED : 0U),
        console_capture, console_capture_length) == 0;
    console_write_text(log_saved ? "Job log saved\n" : "Job log save failed\n");
    /* Same at-least-once rule as programs: dequeue only after the log is saved. */
    if (log_saved) {
        job_queue_remove_completed(user_id, job_id);
        job_notify_completion(user_id, job_id, script_name, 1, exit_status);
    }
    console_write_text("Job ");
    console_write_u32(job_id);
    console_write_text(" exit status: 0x");
    console_write_hex32(exit_status);
    console_write_text("\nJob complete: ");
    console_write_u32(job_id);
    console_write_text("\n");
    return cleanup_failed ? -1 : 0;
}

/*
 * Concurrent script jobs (2026-12-06): RUNJOB *ALL MAXACT(n) runs up to n
 * (1-4) of the ready script jobs at the same time. Each active job has its
 * own kernel stack (a job context, switched by open400i_fiber_switch in
 * syscall.S) and its own copy of the script interpreter's state: the
 * script, variables, block stack, inquiry mode, last message ID, time limit
 * and job log capture, moved in and out of the globals by
 * job_context_move() whenever the jobs change places. The scheduler is
 * cooperative and runs on the console's own stack: each job runs one step
 * and gives way to the next active job (round robin); a job waiting in
 * DLYJOB or RCVDTAQ ... WAIT() gives way until its time is up or an entry
 * arrives. A program (CALL in a script) runs in 20 ms time slices since
 * 2026-12-14: at the end of each the others get a turn
 * (open400i_job_preempt), and each job's program has its own address space
 * and context (user_context_select, kernel/user.c). A step that asks the
 * operator (inquiries, screens) or calls another script (CALL SCRIPT, to
 * its end) holds the others until it finishes. Unlike IBM i there are no
 * subsystems, no priorities and no WRKACTJOB: the console waits for the
 * whole run.
 */
#define JOB_SLOTS 4U
#define JOB_STACK_BYTES 32768U
#define JOB_CONTEXT_BYTES 5120U
#define JOB_SLOT_FREE 0U
#define JOB_SLOT_READY 1U
#define JOB_SLOT_DONE 2U

extern void open400i_fiber_switch(uint64_t *save_sp, uint64_t resume_sp);
extern void open400i_fiber_start(void);
void open400i_fiber_main(void);

static uint8_t job_stacks[JOB_SLOTS][JOB_STACK_BYTES] __attribute__((aligned(16)));
static uint8_t job_contexts[JOB_SLOTS][JOB_CONTEXT_BYTES];
static uint64_t job_stack_pointer[JOB_SLOTS];
static uint64_t scheduler_stack_pointer;
static uint32_t job_slot_state[JOB_SLOTS];
static uint32_t job_slot_id[JOB_SLOTS];
static uint32_t job_slot_limit[JOB_SLOTS];
static char job_slot_script[JOB_SLOTS][OPEN400I_PROGRAM_NAME_BYTES];
static uint32_t job_current = JOB_SLOTS; /* JOB_SLOTS: the scheduler */
static uint32_t jobs_user_id;
static const struct open400i_program_entry *jobs_programs;
static uint32_t jobs_program_count;
static int jobs_cleanup_failed;
static uint32_t jobs_switches;
static uint32_t jobs_most_active;

/* Where context_move() keeps state: a job's area, or a session's. */
static uint8_t *context_area;
static uint32_t context_limit;

static void context_move(void *global, uint32_t size, uint32_t slot,
                         uint32_t *offset, int save)
{
    (void)slot;
    uint8_t *bytes = (uint8_t *)global;
    uint8_t *area = context_area + *offset;
    if (*offset + size > context_limit) { *offset += size; return; } /* checked at start */
    for (uint32_t i = 0; i < size; ++i) {
        if (save) area[i] = bytes[i];
        else bytes[i] = area[i];
    }
    *offset += size;
}

static uint32_t job_state_move(uint32_t slot, int save);

/* Saves (save = 1) or restores the interpreter state of the job in slot;
 * returns the bytes the state takes. */
static uint32_t job_context_move(uint32_t slot, int save)
{
    context_area = job_contexts[slot];
    context_limit = JOB_CONTEXT_BYTES;
    return job_state_move(slot, save);
}

static uint32_t job_state_move(uint32_t slot, int save)
{
    uint32_t at = 0;
    context_move(script_buffer, sizeof(script_buffer), slot, &at, save);
    context_move(&script_call_depth, sizeof(script_call_depth), slot, &at, save);
    context_move(&script_preset_count, sizeof(script_preset_count), slot, &at, save);
    context_move(script_preset_value, sizeof(script_preset_value), slot, &at, save);
    context_move(script_preset_length, sizeof(script_preset_length), slot, &at, save);
    context_move(script_preset_limit, sizeof(script_preset_limit), slot, &at, save);
    context_move(script_preset_decimal, sizeof(script_preset_decimal), slot, &at, save);
    context_move(script_var_names, sizeof(script_var_names), slot, &at, save);
    context_move(script_var_values, sizeof(script_var_values), slot, &at, save);
    context_move(script_var_lengths, sizeof(script_var_lengths), slot, &at, save);
    context_move(script_var_limits, sizeof(script_var_limits), slot, &at, save);
    context_move(script_var_decimal, sizeof(script_var_decimal), slot, &at, save);
    context_move(script_var_scale, sizeof(script_var_scale), slot, &at, save);
    context_move(script_preset_scale, sizeof(script_preset_scale), slot, &at, save);
    context_move(&script_var_count, sizeof(script_var_count), slot, &at, save);
    context_move(&script_value_was_quoted, sizeof(script_value_was_quoted), slot, &at, save);
    context_move(&script_job_user_id, sizeof(script_job_user_id), slot, &at, save);
    context_move(&script_job_number, sizeof(script_job_number), slot, &at, save);
    context_move(&script_inquiry_mode, sizeof(script_inquiry_mode), slot, &at, save);
    context_move(&script_end_severity, sizeof(script_end_severity), slot, &at, save);
    context_move(&script_last_message_id, sizeof(script_last_message_id), slot, &at, save);
    context_move(&unmatched_monitor, sizeof(unmatched_monitor), slot, &at, save);
    context_move(&script_if_state, sizeof(script_if_state), slot, &at, save);
    context_move(script_block_kind, sizeof(script_block_kind), slot, &at, save);
    context_move(script_block_start, sizeof(script_block_start), slot, &at, save);
    context_move(&script_block_depth, sizeof(script_block_depth), slot, &at, save);
    context_move(&script_loop_continue, sizeof(script_loop_continue), slot, &at, save);
    context_move(console_capture, sizeof(console_capture), slot, &at, save);
    context_move(&console_capture_length, sizeof(console_capture_length), slot, &at, save);
    context_move(&console_capture_active, sizeof(console_capture_active), slot, &at, save);
    context_move(&console_capture_truncated, sizeof(console_capture_truncated), slot, &at, save);
    context_move(&failure_message_id, sizeof(failure_message_id), slot, &at, save);
    context_move(&command_completed, sizeof(command_completed), slot, &at, save);
    context_move(&open400i_job_time_limit_seconds,
                 sizeof(open400i_job_time_limit_seconds), slot, &at, save);
    return at;
}

/* Gives the other active jobs a turn. Does nothing outside a MAXACT run,
 * on the scheduler's stack, or inside CALL SCRIPT (whose saved caller state
 * is not per job). */
static void job_yield(void)
{
    sql_service_tick(1); /* between steps and in waits (2026-12-11) */
    if (job_current >= JOB_SLOTS || script_call_depth != 0) return;
    ++jobs_switches;
    open400i_fiber_switch(&job_stack_pointer[job_current],
                          scheduler_stack_pointer);
}

/*
 * A program's time slice is over (open400i_slice_dispatch, kernel/user.c,
 * 2026-12-14): the other active jobs get a turn, as at a script step. Not
 * inside CALL SCRIPT (its caller's state is not per job) or outside a
 * MAXACT run.
 */
void open400i_job_preempt(void)
{
    if (job_current >= JOB_SLOTS || script_call_depth != 0) return;
    ++jobs_switches;
    open400i_fiber_switch(&job_stack_pointer[job_current], scheduler_stack_pointer);
}

static int session_starting;
static void session_main(uint32_t k);

void open400i_fiber_main(void)
{
    if (session_starting) {
        session_starting = 0;
        session_main(session_current); /* does not return */
    }
    uint32_t slot = job_current;
    open400i_job_time_limit_seconds = job_slot_limit[slot];
    if (script_job_run(jobs_user_id, job_slot_id[slot], job_slot_script[slot],
                       jobs_programs, jobs_program_count) < 0)
        jobs_cleanup_failed = 1;
    job_slot_state[slot] = JOB_SLOT_DONE;
    open400i_fiber_switch(&job_stack_pointer[slot], scheduler_stack_pointer);
    for (;;) {
    }
}

/* Prepares slot's stack so the first switch to it enters
 * open400i_fiber_start with the kernel TOC. */
static void job_slot_prepare(uint32_t slot)
{
    register uint64_t toc __asm__("r2");
    uint64_t top = ((uint64_t)(uintptr_t)(job_stacks[slot] + JOB_STACK_BYTES) - 256U) &
                   ~(uint64_t)15U;
    uint64_t frame = top - 224U;
    uint64_t *words = (uint64_t *)(uintptr_t)frame;
    for (uint32_t i = 0; i < 224U / 8U; ++i) words[i] = 0;
    words[0] = top;                                         /* back chain */
    words[192U / 8U] = toc;                                 /* r2 */
    words[208U / 8U] = (uint64_t)(uintptr_t)open400i_fiber_start; /* LR */
    *(uint64_t *)(uintptr_t)top = 0;
    job_stack_pointer[slot] = frame;
    for (uint32_t i = 0; i < JOB_CONTEXT_BYTES; ++i) job_contexts[slot][i] = 0;
}

/*
 * RUNJOB *ALL MAXACT(n): the ready script jobs, oldest first, with up to n
 * active at once. Program jobs stay queued for RUNJOB. Returns -1, or 0 when
 * a program step failed to clean up (the caller halts).
 */
static int jobs_run_concurrent(uint32_t user_id, uint32_t maxact,
                               const struct open400i_program_entry *programs,
                               uint32_t program_count)
{
    if (job_context_move(0, 1) > JOB_CONTEXT_BYTES) {
        console_write_text("Job context area too small.\n");
        return -1;
    }
    if (job_queue_load(user_id) != 0) {
        console_write_text("Job queue data is invalid.\n");
        return -1;
    }
    uint32_t pending_ids[JOB_QUEUE_MAX];
    uint32_t pending_count = 0, skipped_programs = 0;
    for (uint32_t i = 0; i < queued_job_count; ++i) {
        if ((queued_jobs[i].flags & JOB_FLAG_HELD) != 0U) continue;
        if ((queued_jobs[i].flags & JOB_FLAG_SCRIPT) == 0U) {
            ++skipped_programs;
            continue;
        }
        pending_ids[pending_count++] = queued_jobs[i].id;
    }
    if (pending_count == 0) {
        console_write_text("No ready script jobs.\n");
        return -1;
    }
    console_write_text("Running ");
    console_write_u32(pending_count);
    console_write_text(" script job(s), up to ");
    console_write_u32(maxact);
    console_write_text(" at a time.\n");
    if (skipped_programs != 0) {
        console_write_u32(skipped_programs);
        console_write_text(" program job(s) stay queued for RUNJOB.\n");
    }
    /* One address space per active job (2026-12-14). */
    if (maxact > mmu_space_count()) {
        maxact = mmu_space_count();
        console_write_text("Memory allows ");
        console_write_u32(maxact);
        console_write_text(" active job(s) at once.\n");
    }
    /* Programs of jobs side by side run in 20 ms slices. */
    open400i_job_slice_ticks = maxact > 1 ? open400i_timebase_hz / 50U : 0;
    uint64_t slices_before = open400i_job_slices;
    /* The console's own interpreter state (none is running now). */
    jobs_user_id = user_id;
    jobs_programs = programs;
    jobs_program_count = program_count;
    jobs_cleanup_failed = 0;
    jobs_switches = 0;
    jobs_most_active = 0;
    for (uint32_t s = 0; s < JOB_SLOTS; ++s) job_slot_state[s] = JOB_SLOT_FREE;
    uint32_t next_pending = 0, started = 0;
    uint32_t turn = 0;
    for (;;) {
        /* Fill free slots with the next pending job that is still queued
         * and not held (a job may have ended or held another meanwhile). */
        for (uint32_t s = 0; s < maxact; ++s) {
            if (job_slot_state[s] != JOB_SLOT_FREE) continue;
            while (next_pending < pending_count) {
                uint32_t id = pending_ids[next_pending++];
                if (job_queue_load(user_id) != 0) break;
                int index = job_queue_find(id);
                if (index < 0 ||
                    (queued_jobs[index].flags & JOB_FLAG_HELD) != 0U) continue;
                job_slot_id[s] = id;
                job_slot_limit[s] = (queued_jobs[index].flags & JOB_FLAG_LIMIT_MASK) >>
                                    JOB_FLAG_LIMIT_SHIFT;
                for (uint32_t n = 0; n < OPEN400I_PROGRAM_NAME_BYTES; ++n)
                    job_slot_script[s][n] = queued_jobs[index].program_name[n];
                job_slot_prepare(s);
                job_slot_state[s] = JOB_SLOT_READY;
                ++started;
                break;
            }
        }
        uint32_t active = 0;
        for (uint32_t s = 0; s < maxact; ++s)
            if (job_slot_state[s] == JOB_SLOT_READY) ++active;
        if (active == 0) break;
        if (active > jobs_most_active) jobs_most_active = active;
        /* Next ready slot after the last one that ran. */
        uint32_t s = turn;
        for (uint32_t k = 0; k < maxact; ++k) {
            s = (turn + k) % maxact;
            if (job_slot_state[s] == JOB_SLOT_READY) break;
        }
        turn = (s + 1U) % maxact;
        (void)job_context_move(s, 0);
        user_context_select(s); /* its program context and address space */
        job_current = s;
        open400i_fiber_switch(&scheduler_stack_pointer, job_stack_pointer[s]);
        job_current = JOB_SLOTS;
        if (job_slot_state[s] == JOB_SLOT_DONE) job_slot_state[s] = JOB_SLOT_FREE;
        else (void)job_context_move(s, 1);
    }
    console_capture_active = 0;
    console_capture_length = 0;
    open400i_job_time_limit_seconds = 0;
    script_inquiry_mode = INQUIRY_REQUIRED;
    script_end_severity = SCRIPT_ENDSEV_NONE;
    user_context_select(0);
    open400i_job_slice_ticks = 0;
    /* A slice may have left the decrementer short; the idle sleep reads it. */
    __asm__ volatile("mtspr 22,%0" :: "r"(0x7FFFFFFFULL) : "memory");
    console_write_text("RUNJOB *ALL MAXACT finished: ");
    console_write_u32(started);
    console_write_text(" job(s), at most ");
    console_write_u32(jobs_most_active);
    console_write_text(" active at once, ");
    console_write_u32(jobs_switches);
    console_write_text(" turn(s) given way, ");
    console_write_u32((uint32_t)(open400i_job_slices - slices_before));
    console_write_text(" program time slice(s).\n");
    return jobs_cleanup_failed ? 0 : -1;
}

/* SBMJOB SCRIPT library/name: queue a command script as a batch job. */
/*
 * Splits "name [TIMLMT(seconds)]": copies the name (blanks trimmed) into
 * name[capacity] and sets *limit (0 when there is no TIMLMT). Anyone may
 * set a limit up to the current system limit; only a security
 * administrator may go above it (to 3600). Returns 1, or 0 after printing
 * why.
 */
static int submit_split_limit(uint32_t user_id, const char *arguments,
                              char *name, uint32_t capacity, uint32_t *limit)
{
    static const char keyword[] = "TIMLMT(";
    *limit = 0;
    while (*arguments == ' ') ++arguments;
    uint32_t length = 0;
    while (arguments[length] != '\0') ++length;
    while (length != 0 && arguments[length - 1U] == ' ') --length;
    for (uint32_t at = 1; at + sizeof(keyword) - 1U <= length; ++at) {
        if (arguments[at - 1U] != ' ') continue;
        uint32_t k = 0;
        while (k < sizeof(keyword) - 1U &&
               script_upper(arguments[at + k]) == keyword[k]) ++k;
        if (k != sizeof(keyword) - 1U) continue;
        uint32_t value = 0, digits = 0, i = at + k;
        while (i < length && arguments[i] >= '0' && arguments[i] <= '9' &&
               digits < 5U) {
            value = value * 10U + (uint32_t)(arguments[i] - '0');
            ++digits;
            ++i;
        }
        if (digits == 0 || i + 1U != length || arguments[i] != ')' ||
            value == 0 || value > OPEN400I_TIME_LIMIT_MAX) {
            console_write_text("Use TIMLMT(seconds), 1-3600.\n");
            return 0;
        }
        if (value > open400i_user_time_limit_seconds &&
            !profile_store_is_admin(user_id)) {
            console_failure(OPEN400I_MSG_AUTH, "TIMLMT above the system limit needs a security administrator.\n");
            return 0;
        }
        *limit = value;
        length = at;
        while (length != 0 && arguments[length - 1U] == ' ') --length;
        break;
    }
    if (length + 1U > capacity) length = capacity - 1U;
    for (uint32_t i = 0; i < length; ++i) name[i] = arguments[i];
    name[length] = '\0';
    return 1;
}

static void command_submit_script(uint32_t user_id, const char *raw_arguments)
{
    char split[64];
    uint32_t limit = 0;
    if (!submit_split_limit(user_id, raw_arguments, split, sizeof(split), &limit))
        return;
    const char *arguments = split;
    uint32_t length = 0;
    while (arguments[length] != '\0' && arguments[length] != ' ') ++length;
    const char *rest = arguments + length;
    while (*rest == ' ') ++rest;
    if (length == 0 || *rest != '\0') {
        console_failure(OPEN400I_MSG_INPUT, "Usage: SBMJOB SCRIPT library/name\n");
        return;
    }
    /* The queue and log keep 15-character names, so scripts must fit. */
    if (length >= OPEN400I_PROGRAM_NAME_BYTES) {
        console_write_text("Script names are limited to 15 characters, e.g. DEMO/BUILD.\n");
        return;
    }
    char name[OPEN400I_PROGRAM_NAME_BYTES];
    for (uint32_t i = 0; i < OPEN400I_PROGRAM_NAME_BYTES; ++i) name[i] = 0;
    for (uint32_t i = 0; i < length; ++i) {
        char c = arguments[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        name[i] = c;
    }
    int readable = object_store_get_as(user_id, name, length, script_buffer,
                                       SCRIPT_MAX_BYTES);
    if (readable < 0) {
        console_failure(OPEN400I_MSG_NOTFOUND, "Script object not found, not readable, or larger than 1024 bytes.\n");
        return;
    }
    uint32_t job_id = 0;
    int result = job_queue_enqueue(user_id, name,
                                   JOB_FLAG_SCRIPT | (limit << JOB_FLAG_LIMIT_SHIFT),
                                   &job_id);
    if (result != 0) {
        console_write_text(result == -28 ? "Job queue is full.\n"
                                         : "Could not save queued job.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Job ");
    console_write_u32(job_id);
    console_write_text(" submitted (script).\n");
}

static int command_submit_program(uint32_t user_id, const char *program_name,
                                  uint32_t limit)
{
    uint32_t job_id = 0;
    int result = job_queue_enqueue(user_id, program_name,
                                   limit << JOB_FLAG_LIMIT_SHIFT, &job_id);
    if (result != 0) {
        if (result == -28)
            console_failure(OPEN400I_MSG_FULL, "Job queue is full.\n");
        else
            console_write_bytes("Could not save queued job.\n", 27);
        return result;
    }
    console_write_bytes("Job ", 4);
    console_write_u32(job_id);
    console_write_bytes(" submitted.\n", 12);
    return 0;
}

/*
 * Event names, NUL-separated and indexed by event code. One array of
 * characters rather than a table of pointers: the kernel is not relocated
 * for pointer data, and a switch of string literals can become one.
 */
static const char audit_event_names[] =
    "?\0SIGNON\0BAD-PASSWORD\0LOCKED-OUT\0DISABLED-TRY\0PASSWORD-SET\0"
    "CRTUSRPRF\0RESETPWD\0ENABLE\0DISABLE\0DLTUSRPRF\0CHGTIMLMT\0SIGNOFF\0"
    "LOG-RESET\0RECOVERY\0CHGPWDRULE\0GRTPRVAUT\0RVKPRVAUT\0CRTAUTL\0DLTAUTL\0"
    "ADDAUTLE\0RMVAUTLE\0SECAUTL\0";

static void audit_write_event(uint32_t event, uint32_t width)
{
    if (event > AUDIT_EVENT_SECAUTL) event = 0;
    const char *text = audit_event_names;
    for (uint32_t i = 0; i < event; ++i)
        while (*text++ != '\0') {}
    console_write_padded(text, width);
}

static void audit_write_name(const uint8_t *name, uint32_t width)
{
    char text[9];
    for (uint32_t i = 0; i < 8U; ++i) text[i] = (char)name[i];
    text[8] = '\0';
    console_write_padded(text[0] != '\0' ? text : "-", width);
}

/*
 * DSPAUDLOG (security administrators): every kept audit entry, oldest
 * first. DSPAUDLOG n shows only the last n.
 */
/* DSPPWDRULE: the rules every new password must meet. */
static void command_display_password_rules(void)
{
    console_write_text("Password rules: at least ");
    console_write_u32(password_rule_min_length);
    console_write_text(" characters, ");
    console_write_text((password_rule_flags & 1U) != 0U ? "a digit required"
                                                       : "no digit required");
    console_write_text(", not the profile name, not one of the last 3");
    if (password_rule_expire_days == 0) {
        console_write_text(", no expiry.\n");
        return;
    }
    console_write_text(", expires after ");
    console_write_u32(password_rule_expire_days);
    console_write_text(" days.\n");
}

/*
 * CHGPWDRULE [MINLEN(4-32)] [DIGIT(*YES|*NO)] [EXPDAYS(0-366)]
 * (administrators): changes the rules for passwords set from now on and keeps
 * them in SYSTEM/SETTINGS. Existing passwords are not checked again, but
 * EXPDAYS applies to them at their next sign-on.
 */
static void command_change_password_rules_body(uint32_t user_id, const char *arguments);

static void command_change_password_rules(uint32_t user_id, const char *arguments)
{
    object_store_transaction_begin();
    command_change_password_rules_body(user_id, arguments);
    command_transaction_end();
}

static void command_change_password_rules_body(uint32_t user_id, const char *arguments)
{
    if (!command_require_admin(user_id)) return;
    char raw[8];
    int32_t min_length = (int32_t)password_rule_min_length;
    uint32_t flags = password_rule_flags;
    int length_given = script_keyword_value(arguments, "MINLEN", raw, sizeof(raw));
    int valid = length_given != -2;
    if (length_given > 0 &&
        (!script_parse_integer(raw, &min_length) ||
         min_length < (int32_t)OPEN400I_PASSWORD_MIN_LENGTH ||
         min_length > (int32_t)OPEN400I_PASSWORD_MAX_MINLEN)) valid = 0;
    if (length_given == 0) valid = 0;
    int digit_given = script_keyword_value(arguments, "DIGIT", raw, sizeof(raw));
    if (digit_given == -2 || digit_given == 0) valid = 0;
    if (digit_given > 0) {
        if (command_equals(raw, "*YES")) flags |= 1U;
        else if (command_equals(raw, "*NO")) flags &= ~1U;
        else valid = 0;
    }
    int32_t expire_days = (int32_t)password_rule_expire_days;
    int days_given = script_keyword_value(arguments, "EXPDAYS", raw, sizeof(raw));
    if (days_given == -2 || days_given == 0 ||
        (days_given > 0 && (!script_parse_integer(raw, &expire_days) || expire_days < 0 ||
                            expire_days > (int32_t)OPEN400I_PASSWORD_MAX_EXPDAYS)))
        valid = 0;
    if (!valid || (length_given < 0 && digit_given < 0 && days_given < 0)) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: CHGPWDRULE [MINLEN(4-32)] [DIGIT(*YES|*NO)] [EXPDAYS(0-366)]\n");
        return;
    }
    uint32_t previous_length = password_rule_min_length;
    uint32_t previous_flags = password_rule_flags;
    uint32_t previous_days = password_rule_expire_days;
    password_rule_min_length = (uint32_t)min_length;
    password_rule_flags = flags;
    password_rule_expire_days = (uint32_t)expire_days;
    if (settings_save() != 0) {
        password_rule_min_length = previous_length;
        password_rule_flags = previous_flags;
        password_rule_expire_days = previous_days;
        console_write_text("System settings could not be saved; rules unchanged.\n");
        return;
    }
    profile_store_set_rules(password_rule_min_length, (int)(flags & 1U));
    command_display_password_rules();
    audit_record(AUDIT_EVENT_CHGPWDRULE, user_id, 0,
                 password_rule_expire_days * 100U + password_rule_min_length * 2U +
                     (flags & 1U));
}

static void command_display_audit_log(uint32_t user_id, const char *arguments)
{
    if (!command_require_admin(user_id)) return;
    uint32_t limit = AUDIT_MAX;
    while (arguments != 0 && *arguments == ' ') ++arguments;
    if (arguments != 0 && *arguments != '\0' &&
        (!parse_job_id(arguments, &limit) || limit == 0)) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: DSPAUDLOG [count]\n");
        return;
    }
    int count = audit_load();
    if (count < 0) {
        console_write_text("Audit log damaged; the next audited event starts a new one.\n");
        return;
    }
    uint32_t entries = (uint32_t)count;
    uint32_t first = entries > limit ? entries - limit : 0U;
    console_write_text("Audit log: ");
    console_write_u32(entries);
    console_write_text(" of ");
    console_write_u32(AUDIT_MAX);
    console_write_text(" entries kept; next sequence ");
    console_write_u32(job_log_get_be32(audit_buffer, 8));
    console_write_text(".\n  SEQ   DATE       TIME     ACTOR     EVENT         SUBJECT   DETAIL\n");
    for (uint32_t i = first; i < entries; ++i) {
        const uint8_t *entry = audit_buffer + AUDIT_HEADER_BYTES + i * AUDIT_ENTRY_BYTES;
        console_write_text("  ");
        console_write_u32_padded(job_log_get_be32(entry, 0), 5);
        uint32_t date = job_log_get_be32(entry, 4);
        if (date == 0) console_write_text(" (no clock)         ");
        else job_time_write(date, job_log_get_be32(entry, 8));
        console_write_text(" ");
        audit_write_name(entry + 24, 10);
        audit_write_event(job_log_get_be32(entry, 12), 14);
        audit_write_name(entry + 32, 10);
        console_write_u32(job_log_get_be32(entry, 20));
        console_write_text("\n");
    }
}

/*
 * Networking commands (2026-12-06). NETSTAT shows the interface (MAC and
 * the fixed address) and its counters; PING a.b.c.d [COUNT(1-10)] sends
 * echo requests and shows each round trip. See kernel/net.c.
 */
static void console_write_ip(const uint8_t ip[4])
{
    for (uint32_t i = 0; i < 4U; ++i) {
        if (i != 0) console_write_text(".");
        console_write_u32(ip[i]);
    }
}

static void netstat_sessions(void);

static void command_netstat(void)
{
    if (!net_ready()) {
        console_write_text("No network interface (start QEMU with -nic user,model=spapr-vlan).\n");
        return;
    }
    static const char hex[] = "0123456789abcdef";
    uint8_t mac[6], ip[4];
    net_mac(mac);
    net_ip(ip);
    console_write_text("Interface: virtual LAN, MAC ");
    for (uint32_t i = 0; i < 6U; ++i) {
        if (i != 0) console_write_text(":");
        console_write_bytes(&hex[mac[i] >> 4], 1);
        console_write_bytes(&hex[mac[i] & 0xFU], 1);
    }
    console_write_text("\n  Address: ");
    console_write_ip(ip);
    console_write_text("/24, gateway 10.0.2.2\n");
    struct net_counts counts;
    net_counts_get(&counts);
    console_write_text("  Frames in: ");
    console_write_u32(counts.frames_in);
    console_write_text(", out: ");
    console_write_u32(counts.frames_out);
    console_write_text(", dropped: ");
    console_write_u32(counts.dropped);
    console_write_text("\n  ARP replies: ");
    console_write_u32(counts.arp_replies);
    console_write_text(", pings answered: ");
    console_write_u32(counts.pings_answered);
    console_write_text(", UDP echoed: ");
    console_write_u32(counts.udp_echoed);
    console_write_text("\n  Services: ICMP echo, UDP echo (port 7), remote console (TCP port 23),\n"
                       "    5250 sessions (TCP port 5250), SQL service (TCP port 4400),\n"
                       "    separate sessions (TCP port 2424)\n");
    console_write_text("  Remote console: ");
    int mode = net_remote_mode();
    if (mode == 2) console_write_text("5250 session");
    else if (mode == 1) console_write_text("connected");
    else console_write_text("not connected");
    console_write_text(", connections so far: ");
    console_write_u32(net_remote_connections());
    uint32_t signed_on = 0, open = 0;
    for (uint32_t slot = 0; slot < NET_SERVICE_SLOTS; ++slot) {
        if (net_service_connected(slot)) ++open;
        if (sql_clients[slot].stage == 3) ++signed_on;
    }
    console_write_text("\n  SQL service: ");
    console_write_u32(open);
    console_write_text(" of ");
    console_write_u32(NET_SERVICE_SLOTS);
    console_write_text(" connections open, ");
    console_write_u32(signed_on);
    console_write_text(" signed on, ");
    console_write_u32(sql_service_waited);
    console_write_text(" statement(s) waited for a command\n");
    netstat_sessions();
}

/* Parses a.b.c.d; returns the text after it, or 0. */
static const char *parse_ip(const char *text, uint8_t ip[4])
{
    for (uint32_t part = 0; part < 4U; ++part) {
        uint32_t value = 0, digits = 0;
        while (*text >= '0' && *text <= '9' && digits < 4U) {
            value = value * 10U + (uint32_t)(*text - '0');
            ++text;
            ++digits;
        }
        if (digits == 0 || digits > 3U || value > 255U) return 0;
        ip[part] = (uint8_t)value;
        if (part < 3U) {
            if (*text != '.') return 0;
            ++text;
        }
    }
    return text;
}

static void command_ping(const char *arguments)
{
    uint8_t ip[4];
    uint32_t count = 3;
    const char *rest = parse_ip(arguments, ip);
    if (rest != 0 && *rest == ' ') {
        ++rest;
        const char *open = rest;
        static const char keyword[] = "COUNT(";
        uint32_t k = 0;
        while (keyword[k] != '\0') {
            char c = open[k];
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if (c != keyword[k]) break;
            ++k;
        }
        count = 0;
        if (keyword[k] == '\0' && open[k] >= '1' && open[k] <= '9') {
            count = (uint32_t)(open[k] - '0');
            ++k;
            if (open[k] == '0' && count == 1U) {
                count = 10;
                ++k;
            }
            if (open[k] != ')' || open[k + 1U] != '\0') count = 0;
        }
        if (count == 0) rest = 0;
    } else if (rest != 0 && *rest != '\0') {
        rest = 0;
    }
    if (rest == 0) {
        console_write_text("Usage: PING a.b.c.d [COUNT(1-10)]\n");
        return;
    }
    if (!net_ready()) {
        console_write_text("No network interface (start QEMU with -nic user,model=spapr-vlan).\n");
        return;
    }
    uint32_t replies = 0;
    for (uint32_t sequence = 1; sequence <= count; ++sequence) {
        int64_t microseconds = net_ping(ip, sequence);
        if (microseconds == -1) {
            console_write_text("No ARP reply from ");
            console_write_ip(ip);
            console_write_text(" (or its gateway).\n");
            break;
        }
        console_write_text("Echo ");
        console_write_u32(sequence);
        if (microseconds < 0) {
            console_write_text(": no reply within 1 s\n");
            continue;
        }
        ++replies;
        console_write_text(": reply from ");
        console_write_ip(ip);
        console_write_text(" in ");
        console_write_u32((uint32_t)microseconds);
        console_write_text(" us\n");
    }
    console_write_text("PING ");
    console_write_ip(ip);
    console_write_text(": ");
    console_write_u32(replies);
    console_write_text(" of ");
    console_write_u32(count);
    console_write_text(" replies.\n");
}

/*
 * DSPSYSSTS: a one-screen summary of the running system, for anyone. Up
 * time counts from the start of the timebase (QEMU starts it at power-on).
 */
static void command_display_system_status(void)
{
    console_write_text("System status:\n  Up time: ");
    console_write_u32((uint32_t)(console_timebase() / open400i_timebase_hz));
    console_write_text(" s\n");
    clock_write_now("  Date and time: ");
    console_write_text("  Memory: ");
    console_write_u32((uint32_t)(open400i_memory_size >> 20));
    console_write_text(" MiB\n  Profiles: ");
    console_write_u32(profile_store_count());
    console_write_text(" of ");
    console_write_u32(OPEN400I_MAX_USER_PROFILES);
    console_write_text("\n");
    uint32_t objects = 0, capacity = 0, used = 0, log_capacity = 0, bank = 0;
    if (object_store_usage(&objects, &capacity, &used, &log_capacity, &bank) == 0) {
        console_write_text("  Objects: ");
        console_write_u32(objects);
        console_write_text(" of ");
        console_write_u32(capacity);
        console_write_text("\n  Object log: ");
        console_write_u32(used);
        console_write_text(" of ");
        console_write_u32(log_capacity);
        console_write_text(" sectors used in bank ");
        console_write_u32(bank);
        console_write_text("\n");
        /* Remounts after a storage error since boot (2026-12-06). */
        console_write_text("  Storage recoveries: ");
        console_write_u32(object_store_recoveries());
        console_write_text("\n");
        /* Commands whose writes went to disk as one group (2026-12-14). */
        console_write_text("  Object transactions: ");
        console_write_u32(object_store_transactions());
        console_write_text("\n");
        /* Object-store disk commands since boot; one command moves up to
         * 8 sectors and up to 4 commands are in flight at once (2026-12-06). */
        uint32_t disk_counts[7];
        vscsi_store_counts(disk_counts);
        console_write_text("  Disk reads: ");
        console_write_u32(disk_counts[0]);
        console_write_text(" commands, ");
        console_write_u32(disk_counts[1]);
        console_write_text(" sectors\n  Disk writes: ");
        console_write_u32(disk_counts[2]);
        console_write_text(" commands, ");
        console_write_u32(disk_counts[3]);
        console_write_text(" sectors\n  Disk queue: ");
        console_write_u32(disk_counts[4]);
        console_write_text(" queued transfers, up to ");
        console_write_u32(disk_counts[5]);
        console_write_text(" commands in flight, ");
        console_write_u32(disk_counts[6]);
        console_write_text(" answered out of order\n");
    } else {
        console_write_text("  Objects: store not available\n");
    }
    console_write_text("  Program time limit: ");
    console_write_u32(open400i_user_time_limit_seconds);
    console_write_text(" s\n");    /* Waits for a key that slept until the next tick (2026-12-11). */
    console_write_text("  Idle sleeps: ");
    console_write_u32((uint32_t)open400i_idle_cedes);
    console_write_text(", device interrupts: ");
    console_write_u32((uint32_t)open400i_interrupts_taken());
    console_write_text(" (from ");
    console_write_u32((uint32_t)(device_interrupts > 0 ? device_interrupts : 0));
    console_write_text(" device(s))\n");
}

/* Minimal CL-like command loop for objects, jobs, profiles, and signoff. */
/*
 * RUNJOB *ALL: run up to the number of ready jobs counted when the command
 * was given, one at a time. The count survives returning to the caller to run
 * a program, so the loop below picks up the next job when the menu is
 * re-entered. Bounding it by the starting count means a job that stays
 * queued (for example its log could not be saved) is not retried forever.
 */
static uint32_t run_all_remaining;
static uint32_t run_all_started;

static uint32_t job_queue_ready_count(uint32_t user_id)
{
    if (job_queue_load(user_id) != 0) return 0;
    uint32_t ready = 0;
    for (uint32_t i = 0; i < queued_job_count; ++i)
        if ((queued_jobs[i].flags & JOB_FLAG_HELD) == 0U) ++ready;
    return ready;
}


/*
 * Stream files (2026-12-06; kernel/stream_file.c): WRKSTMF, DSPSTMF,
 * DLTSTMF, EDTSTMF, and CRTBNDC, which runs the in-system C compiler (the
 * catalog program OCC) on one. A compiled program is the stream file
 * NAME.PGM; CALL NAME runs it when NAME is not a catalog program.
 */
#define STREAM_EDIT_BYTES 65536U
#define STREAM_PROGRAM_SELECTION 0x10000
static uint8_t stream_buffer[STREAM_EDIT_BYTES];
/* The CALL name of the stream-file program kernel_main is to run. */
static char stream_program_call_name[OPEN400I_PROGRAM_NAME_BYTES];

/* The next word of `*cursor` as a stream-file name; 0 after a usage message. */
static uint32_t stream_name_argument(const char **cursor, char name[STREAM_FILE_NAME_BYTES],
                                     const char *usage)
{
    const char *p = *cursor;
    while (*p == ' ') ++p;
    uint32_t length = 0;
    while (p[length] != '\0' && p[length] != ' ') {
        if (length + 1U >= STREAM_FILE_NAME_BYTES) {
            console_failure(OPEN400I_MSG_TOOLONG, "Stream file names have at most 63 characters.\n");
            return 0;
        }
        name[length] = p[length];
        ++length;
    }
    name[length] = '\0';
    if (length == 0) {
        console_failure(OPEN400I_MSG_INPUT, usage);
        return 0;
    }
    if (!stream_file_name_valid(name, length)) {
        console_failure(OPEN400I_MSG_INPUT,
                        "Stream file names use A-Z a-z 0-9 . _ - and / between parts.\n");
        return 0;
    }
    *cursor = p + length;
    return length;
}

static void stream_failure(int result, const char *what)
{
    if (result == -19) {
        console_failure(OPEN400I_MSG_STORAGE,
                        "No stream-file area: the disk is smaller than 64 MiB.\n");
        return;
    }
    console_failure_result(result, what);
    switch (result) {
    case -2: console_write_text("  (no such stream file)\n"); break;
    case -13: console_write_text("  (it belongs to another profile)\n"); break;
    case -27: console_write_text("  (larger than 32 MiB)\n"); break;
    case -28: console_write_text("  (the stream-file area or its directory is full)\n"); break;
    default: break;
    }
}

/*
 * HELP name (2026-12-07): the entries of the HELP text (a line that does
 * not start with a blank, with the indented lines after it) that name the
 * command as a whole word, in any case. Returns how many were shown.
 */
static uint32_t help_show_command(const char *help, uint32_t size, const char *topic)
{
    char word[12];
    uint32_t word_length = 0;
    while (*topic == ' ') ++topic;
    while (topic[word_length] != '\0' && topic[word_length] != ' ') {
        if (word_length + 1U >= sizeof(word)) return 0;
        word[word_length] = menu_upper(topic[word_length]);
        ++word_length;
    }
    if (word_length == 0) return 0;
    uint32_t shown = 0, start = 0;
    while (start < size) {
        uint32_t end = start;
        do {
            while (end < size && help[end] != '\n') ++end;
            if (end < size) ++end;
        } while (end < size && help[end] == ' ');
        int found = 0;
        for (uint32_t i = start; !found && i + word_length <= end; ++i) {
            if (i > start) {
                char before = menu_upper(help[i - 1U]);
                if ((before >= 'A' && before <= 'Z') || (before >= '0' && before <= '9')) continue;
            }
            uint32_t n = 0;
            while (n < word_length && menu_upper(help[i + n]) == word[n]) ++n;
            if (n != word_length) continue;
            char after = i + n < end ? menu_upper(help[i + n]) : ' ';
            if ((after >= 'A' && after <= 'Z') || (after >= '0' && after <= '9')) continue;
            found = 1;
        }
        if (found) {
            console_write_bytes(help + start, end - start);
            ++shown;
        }
        start = end;
    }
    return shown;
}

/*
 * WRKFILE [library] (2026-12-07): the physical and logical files the
 * profile can read, with their live records and key (a logical file names
 * the physical file under it). Work with Database Files shows the list.
 */
static void command_work_files(uint32_t user_id, const char *arguments,
                               uint8_t *objects, uint32_t capacity)
{
    char library[12];
    uint32_t library_length = 0;
    const char *p = arguments;
    while (*p == ' ') ++p;
    while (p[library_length] != '\0' && p[library_length] != ' ') {
        if (library_length + 1U >= sizeof(library) - 1U) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: WRKFILE [library]\n");
            return;
        }
        library[library_length] = menu_upper(p[library_length]);
        ++library_length;
    }
    if (library_length != 0) library[library_length++] = '/';
    int count = object_store_list_as(user_id, objects, capacity);
    if (count < 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Object list failed.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Database files you can read:\n");
    console_write_text("  FILE                  TYPE  RECORDS  KEY\n");
    uint32_t shown = 0;
    for (int i = 0; i < count; ++i) {
        const char *name = (const char *)(objects + (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
        uint32_t length = object_entry_length(objects, (uint32_t)i);
        if (is_library_marker(name, length) || length < library_length) continue;
        int match = 1;
        for (uint32_t n = 0; n < library_length; ++n)
            if (menu_upper(name[n]) != library[n]) match = 0;
        if (!match) continue;
        /* Only record files load; other objects are skipped. */
        if (record_file_load_as(user_id, name, length) != 0) continue;
        uint32_t active = 0;
        for (uint32_t rrn = 1; rrn <= pf_slots; ++rrn)
            if (pf_slot(rrn)[0] == 1U) ++active;
        char padded[OPEN400I_OBJECT_NAME_BYTES + 1U];
        for (uint32_t n = 0; n < length; ++n) padded[n] = name[n];
        padded[length] = '\0';
        console_write_text("  ");
        console_write_padded(padded, 22);
        console_write_text(record_file_is_logical() ? "LF    " : "PF    ");
        console_write_u32_padded(active, 7);
        console_write_text("  ");
        uint32_t fields = record_file_field_count();
        uint32_t keys = 0;
        for (uint32_t k = 1; k <= 8U; ++k)
            for (uint32_t f = 0; f < fields; ++f) {
                uint32_t code = record_file_field_key(f);
                if ((code & 0x7FU) != k) continue;
                const char *field_name = 0;
                char type = 0;
                uint32_t field_length = 0, offset = 0;
                record_file_field(f, &field_name, &type, &field_length, &offset);
                uint32_t trimmed = 0;
                while (trimmed < 10U && field_name[trimmed] != ' ' && field_name[trimmed] != '\0') ++trimmed;
                if (keys++ != 0) console_write_text(" ");
                console_write_bytes(field_name, trimmed);
                if (code & 0x80U) console_write_text(" *DESCEND");
            }
        if (keys == 0 && pf_keylen != 0) {
            console_write_text("first ");
            console_write_u32(pf_keylen);
            console_write_text(" characters");
        } else if (keys == 0) {
            console_write_text("(arrival order)");
        }
        if (record_file_is_logical()) {
            uint32_t physical_length = 0;
            const char *physical = record_file_physical(&physical_length);
            console_write_text(", over ");
            console_write_bytes(physical, physical_length);
        }
        console_write_text("\n");
        ++shown;
    }
    if (shown == 0) console_write_text("  (none: CRTPF or SQL CREATE TABLE makes one)\n");
}

/*
 * WRKDTAQ [library] (2026-12-07): the data queues the profile can read,
 * with their entries, entry length and key length. Work with Data Queues
 * shows the list.
 */
static void command_work_data_queues(uint32_t user_id, const char *arguments,
                                     uint8_t *objects, uint32_t capacity)
{
    char library[12];
    uint32_t library_length = 0;
    const char *p = arguments;
    while (*p == ' ') ++p;
    while (p[library_length] != '\0' && p[library_length] != ' ') {
        if (library_length + 1U >= sizeof(library) - 1U) {
            console_failure(OPEN400I_MSG_INPUT, "Usage: WRKDTAQ [library]\n");
            return;
        }
        library[library_length] = menu_upper(p[library_length]);
        ++library_length;
    }
    if (library_length != 0) library[library_length++] = '/';
    int count = object_store_list_as(user_id, objects, capacity);
    if (count < 0) {
        console_failure(OPEN400I_MSG_STORAGE, "Object list failed.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Data queues you can read:\n");
    console_write_text("  QUEUE                 ENTRIES  MAXLEN  KEYLEN\n");
    uint32_t shown = 0;
    for (int i = 0; i < count; ++i) {
        const char *name = (const char *)(objects + (uint32_t)i * OPEN400I_OBJECT_LIST_ENTRY_BYTES);
        uint32_t length = object_entry_length(objects, (uint32_t)i);
        if (is_library_marker(name, length) || length < library_length) continue;
        int match = 1;
        for (uint32_t n = 0; n < library_length; ++n)
            if (menu_upper(name[n]) != library[n]) match = 0;
        if (!match) continue;
        /* Only data queues load; other objects are skipped. */
        if (data_queue_load_as(user_id, name, length) != 0) continue;
        char padded[OPEN400I_OBJECT_NAME_BYTES + 1U];
        for (uint32_t n = 0; n < length; ++n) padded[n] = name[n];
        padded[length] = '\0';
        console_write_text("  ");
        console_write_padded(padded, 22);
        console_write_u32_padded(data_queue_count(), 9);
        console_write_u32_padded(data_queue_maxlen(), 8);
        if (data_queue_keylen() != 0) console_write_u32(data_queue_keylen());
        else console_write_text("-");
        console_write_text("\n");
        ++shown;
    }
    if (shown == 0) console_write_text("  (none: CRTDTAQ makes one)\n");
}

/*
 * Spooled files (2026-12-08): each is a stream file of its owner named
 * QSPL/U<profile id>-<number>.txt. Its first line is "Output of: " and the
 * command; the rest is what the command printed. Numbers count up per
 * profile. WRKSPLF lists them, DSPSPLF shows one, DLTSPLF deletes,
 * CPYSPLF copies one to a stream file.
 */
#define SPOOL_MAX 120U
static char spool_command[100];
static int printer_writer_on; /* STRPRTWTR: new spooled files print by themselves */
static int spool_read(uint32_t user_id, uint32_t number);
static void spool_print(uint32_t user_id, uint32_t number);
static uint32_t keyword_value(const char *arguments, const char *keyword, char *out,
                              uint32_t capacity);

static uint32_t spool_name(uint32_t user_id, uint32_t number, char name[STREAM_FILE_NAME_BYTES])
{
    uint32_t n = 0;
    static const char prefix[] = "QSPL/U";
    for (uint32_t i = 0; prefix[i] != '\0'; ++i) name[n++] = prefix[i];
    char digits[10];
    uint32_t d = 0, v = user_id;
    do { digits[d++] = (char)('0' + v % 10U); v /= 10U; } while (v != 0);
    while (d != 0) name[n++] = digits[--d];
    name[n++] = '-';
    v = number;
    for (uint32_t i = 0; i < 6U; ++i) {
        name[n + 5U - i] = (char)('0' + v % 10U);
        v /= 10U;
    }
    n += 6U;
    name[n++] = '.';
    name[n++] = 't';
    name[n++] = 'x';
    name[n++] = 't';
    name[n] = '\0';
    return n;
}

/* The profile's spooled-file numbers, smallest first; -1 if not readable. */
static int spool_numbers(uint32_t user_id, uint32_t *numbers, uint32_t *sizes)
{
    static uint8_t list[STREAM_FILE_MAX_COUNT * STREAM_FILE_LIST_ENTRY_BYTES];
    int count = stream_file_list(user_id, list, sizeof(list));
    if (count < 0) return count;
    char prefix[STREAM_FILE_NAME_BYTES];
    uint32_t prefix_length = spool_name(user_id, 0, prefix) - 10U; /* up to the '-' */
    uint32_t found = 0;
    for (int i = 0; i < count && found < SPOOL_MAX; ++i) {
        const uint8_t *e = list + (uint32_t)i * STREAM_FILE_LIST_ENTRY_BYTES;
        uint32_t owner = ((uint32_t)e[68] << 24) | ((uint32_t)e[69] << 16) |
                         ((uint32_t)e[70] << 8) | e[71];
        if (owner != user_id) continue;
        int match = 1;
        for (uint32_t k = 0; k < prefix_length; ++k)
            if ((char)e[k] != prefix[k]) match = 0;
        if (!match) continue;
        uint32_t value = 0, k = prefix_length;
        while (k < prefix_length + 6U && e[k] >= '0' && e[k] <= '9')
            value = value * 10U + (uint32_t)(e[k++] - '0');
        if (k != prefix_length + 6U || e[k] != '.') continue;
        uint32_t size = ((uint32_t)e[64] << 24) | ((uint32_t)e[65] << 16) |
                        ((uint32_t)e[66] << 8) | e[67];
        uint32_t at = found++;
        while (at != 0 && numbers[at - 1U] > value) {
            numbers[at] = numbers[at - 1U];
            sizes[at] = sizes[at - 1U];
            --at;
        }
        numbers[at] = value;
        sizes[at] = size;
    }
    return (int)found;
}

static uint32_t spool_text_lines(const char *text, uint32_t length)
{
    uint32_t lines = 0;
    for (uint32_t i = 0; i < length; ++i)
        if (text[i] == '\n') ++lines;
    if (length != 0 && text[length - 1U] != '\n') ++lines;
    return lines;
}

/*
 * Called with each command line: one that ends with OUTPUT(*PRINT) loses
 * that ending and turns the capture on. 1 when it did, 0 for other lines,
 * -1 when the command cannot be spooled (after a message).
 */
static int spool_start(char *command)
{
    static const char suffix[] = "OUTPUT(*PRINT)";
    const uint32_t suffix_length = sizeof(suffix) - 1U;
    uint32_t n = 0;
    while (command[n] != '\0') ++n;
    while (n != 0 && command[n - 1U] == ' ') --n;
    if (n < suffix_length) return 0;
    for (uint32_t i = 0; i < suffix_length; ++i)
        if (menu_upper(command[n - suffix_length + i]) != suffix[i]) return 0;
    if (n > suffix_length && command[n - suffix_length - 1U] != ' ') return 0;
    uint32_t end = n - suffix_length;
    while (end != 0 && command[end - 1U] == ' ') --end;
    command[end] = '\0';
    char a = end > 0 ? menu_upper(command[0]) : ' ';
    char b = end > 1 ? menu_upper(command[1]) : ' ';
    char c = end > 2 ? menu_upper(command[2]) : ' ';
    int display = (a == 'D' && b == 'S' && c == 'P') || (a == 'W' && b == 'R' && c == 'K') ||
                  command_argument(command, "HELP") != 0 || command_argument(command, "SQL") != 0 ||
                  command_argument(command, "CALL") != 0;
    if (!display) {
        console_failure(OPEN400I_MSG_INPUT,
                        "OUTPUT(*PRINT) goes with DSP... and WRK... commands, HELP, SQL and CALL.\n");
        return -1;
    }
    menu_copy(spool_command, sizeof(spool_command), command);
    spool_program_only = command_argument(command, "CALL") != 0;
    spool_capture_length = 0;
    spool_capture_truncated = 0;
    spool_escape = 0;
    static const char header[] = "Output of: ";
    for (uint32_t i = 0; header[i] != '\0'; ++i) spool_capture[spool_capture_length++] = header[i];
    for (uint32_t i = 0; spool_command[i] != '\0'; ++i)
        spool_capture[spool_capture_length++] = spool_command[i];
    spool_capture[spool_capture_length++] = '\n';
    spool_capture_on = 1;
    return 1;
}

/* After the command: the capture becomes the profile's next spooled file. */
static void spool_finish(uint32_t user_id)
{
    spool_capture_on = 0;
    static uint32_t numbers[SPOOL_MAX], sizes[SPOOL_MAX];
    int count = spool_numbers(user_id, numbers, sizes);
    if (count < 0) {
        stream_failure(count, "Spooled file not written.\n");
        return;
    }
    uint32_t number = count == 0 ? 1U : numbers[count - 1] + 1U;
    if (number > 999999U) {
        console_failure(OPEN400I_MSG_FULL, "Spooled file numbers are used up; DLTSPLF *ALL.\n");
        return;
    }
    char name[STREAM_FILE_NAME_BYTES];
    uint32_t length = spool_name(user_id, number, name);
    int result = stream_file_write(user_id, name, length, spool_capture, spool_capture_length);
    if (result < 0) {
        stream_failure(result, "Spooled file not written.\n");
        return;
    }
    console_write_text("Spooled file ");
    console_write_u32(number);
    console_write_text(" written: ");
    console_write_u32(spool_text_lines(spool_capture, spool_capture_length) - 1U);
    console_write_text(" line(s) of ");
    console_write_text(spool_command);
    console_write_text(".\nDSPSPLF ");
    console_write_u32(number);
    console_write_text(" shows it; WRKSPLF lists your spooled files.\n");
    if (spool_capture_truncated) console_write_text("  (The output was cut at 32 KiB.)\n");
    if (printer_writer_on) spool_print(user_id, number);
}

/* A spooled-file number argument (*ALL gives 0 when allowed); -1 if none. */
static int spool_number_argument(const char **cursor, int allow_all)
{
    const char *p = *cursor;
    while (*p == ' ') ++p;
    if (allow_all && menu_upper(p[0]) == '*' && menu_upper(p[1]) == 'A' &&
        menu_upper(p[2]) == 'L' && menu_upper(p[3]) == 'L' && (p[4] == '\0' || p[4] == ' ')) {
        *cursor = p + 4;
        return 0;
    }
    uint32_t value = 0, digits = 0;
    while (p[digits] >= '0' && p[digits] <= '9' && digits < 6U) {
        value = value * 10U + (uint32_t)(p[digits] - '0');
        ++digits;
    }
    if (digits == 0 || value == 0 || (p[digits] != '\0' && p[digits] != ' ')) return -1;
    *cursor = p + digits;
    return (int)value;
}

/* Reads spooled file `number` into stream_buffer; its size, or -1 after a message. */
static int spool_read(uint32_t user_id, uint32_t number)
{
    char name[STREAM_FILE_NAME_BYTES];
    uint32_t length = spool_name(user_id, number, name);
    int got = stream_file_read(user_id, name, length, 0, stream_buffer, STREAM_EDIT_BYTES);
    if (got < 0) {
        if (got == -2) console_failure(OPEN400I_MSG_NOTFOUND, "No such spooled file; WRKSPLF lists yours.\n");
        else stream_failure(got, "Spooled file not readable.\n");
        return -1;
    }
    return got;
}

/*
 * Prints spooled file `number`: a heading line, the file, and a form feed,
 * so each one starts a new page. Messages tell what happened.
 */
static void spool_print(uint32_t user_id, uint32_t number)
{
    if (!printer_present()) {
        console_failure(OPEN400I_MSG_NOTFOUND,
                        "No printer: start QEMU with one (make run does; see HELP PRTSPLF).\n");
        return;
    }
    int size = spool_read(user_id, number);
    if (size < 0) return;
    char heading[48];
    static const char text[] = "Open400i spooled file ";
    uint32_t n = 0;
    for (uint32_t i = 0; text[i] != '\0'; ++i) heading[n++] = text[i];
    char digits[10];
    uint32_t d = 0, v = number;
    do { digits[d++] = (char)('0' + v % 10U); v /= 10U; } while (v != 0);
    while (d != 0) heading[n++] = digits[--d];
    heading[n++] = '\n';
    heading[n++] = '\n';
    if (printer_write(heading, n) != 0 ||
        printer_write((const char *)stream_buffer, (uint32_t)size) != 0 ||
        (size != 0 && stream_buffer[size - 1] != '\n' && printer_write("\n", 1) != 0) ||
        printer_write("\f", 1) != 0) {
        console_failure(OPEN400I_MSG_STORAGE, "The printer did not take the output.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Spooled file ");
    console_write_u32(number);
    console_write_text(" printed.\n");
}

static void command_print_spooled_file(uint32_t user_id, const char *arguments)
{
    int number = spool_number_argument(&arguments, 0);
    if (number <= 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: PRTSPLF number (WRKSPLF lists them)\n");
        return;
    }
    spool_print(user_id, (uint32_t)number);
}

static void command_work_spooled_files(uint32_t user_id)
{
    static uint32_t numbers[SPOOL_MAX], sizes[SPOOL_MAX];
    int count = spool_numbers(user_id, numbers, sizes);
    if (count < 0) {
        stream_failure(count, "Spooled files not available.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Your spooled files:\n");
    console_write_text("  SPLF    LINES  BYTES   OUTPUT OF\n");
    for (int i = 0; i < count; ++i) {
        int size = spool_read(user_id, numbers[i]);
        if (size < 0) return;
        uint32_t first = 0;
        while (first < (uint32_t)size && stream_buffer[first] != '\n') ++first;
        console_write_text("  ");
        console_write_u32_padded(numbers[i], 8);
        console_write_u32_padded(spool_text_lines((const char *)stream_buffer, (uint32_t)size) - 1U, 7);
        console_write_u32_padded(sizes[i], 8);
        uint32_t from = 11U; /* after "Output of: " */
        uint32_t shown = first > from ? first - from : 0;
        if (shown > 40U) shown = 40U;
        console_write_bytes((const char *)stream_buffer + from, shown);
        console_write_text("\n");
    }
    if (count == 0) console_write_text("  (none: add OUTPUT(*PRINT) to a DSP or WRK command)\n");
    console_write_text(printer_present() ? (printer_writer_on ? "Printer: writer started.\n"
                                                              : "Printer: ready (STRPRTWTR prints new ones).\n")
                                         : "Printer: none.\n");
}

static void command_display_spooled_file(uint32_t user_id, const char *arguments)
{
    int number = spool_number_argument(&arguments, 0);
    if (number <= 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: DSPSPLF number (WRKSPLF lists them)\n");
        return;
    }
    int size = spool_read(user_id, (uint32_t)number);
    if (size < 0) return;
    command_completed = 1;
    console_write_text("Spooled file ");
    console_write_u32((uint32_t)number);
    console_write_text(":\n");
    console_write_bytes((const char *)stream_buffer, (uint32_t)size);
    if (size != 0 && stream_buffer[size - 1] != '\n') console_write_text("\n");
}

static void command_delete_spooled_file(uint32_t user_id, const char *arguments)
{
    int number = spool_number_argument(&arguments, 1);
    if (number < 0) {
        console_failure(OPEN400I_MSG_INPUT, "Usage: DLTSPLF number|*ALL\n");
        return;
    }
    static uint32_t numbers[SPOOL_MAX], sizes[SPOOL_MAX];
    int count = 1;
    if (number == 0) {
        count = spool_numbers(user_id, numbers, sizes);
        if (count < 0) {
            stream_failure(count, "Spooled files not available.\n");
            return;
        }
    } else {
        numbers[0] = (uint32_t)number;
    }
    for (int i = 0; i < count; ++i) {
        char name[STREAM_FILE_NAME_BYTES];
        uint32_t length = spool_name(user_id, numbers[i], name);
        int result = stream_file_delete(user_id, name, length);
        if (result == -2) {
            console_failure(OPEN400I_MSG_NOTFOUND, "No such spooled file; WRKSPLF lists yours.\n");
            return;
        }
        if (result < 0) {
            stream_failure(result, "Spooled file not deleted.\n");
            return;
        }
    }
    command_completed = 1;
    console_write_u32((uint32_t)count);
    console_write_text(" spooled file(s) deleted.\n");
}

static void command_copy_spooled_file(uint32_t user_id, const char *arguments)
{
    static const char usage[] = "Usage: CPYSPLF number TOSTMF(name)\n";
    int number = spool_number_argument(&arguments, 0);
    char target[STREAM_FILE_NAME_BYTES];
    uint32_t target_length = number > 0 ? keyword_value(arguments, "TOSTMF", target, sizeof(target)) : 0;
    if (target_length == 0) {
        console_failure(OPEN400I_MSG_INPUT, usage);
        return;
    }
    if (!stream_file_name_valid(target, target_length)) {
        console_failure(OPEN400I_MSG_INPUT,
                        "Stream file names use A-Z a-z 0-9 . _ - and / between parts.\n");
        return;
    }
    int size = spool_read(user_id, (uint32_t)number);
    if (size < 0) return;
    int result = stream_file_write(user_id, target, target_length, stream_buffer, (uint32_t)size);
    if (result < 0) {
        stream_failure(result, "Stream file not written.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Spooled file ");
    console_write_u32((uint32_t)number);
    console_write_text(" copied to ");
    console_write_text(target);
    console_write_text(".\n");
}

static void command_work_stream_files(uint32_t user_id)
{
    static uint8_t list[STREAM_FILE_MAX_COUNT * STREAM_FILE_LIST_ENTRY_BYTES];
    int count = stream_file_list(user_id, list, sizeof(list));
    if (count < 0) {
        stream_failure(count, "Stream files not available.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Stream files you can read:\n");
    if (count == 0) console_write_text("  (none)\n");
    for (int i = 0; i < count; ++i) {
        const uint8_t *e = list + (uint32_t)i * STREAM_FILE_LIST_ENTRY_BYTES;
        uint32_t length = 0;
        while (length < STREAM_FILE_NAME_BYTES && e[length] != 0) ++length;
        uint32_t size = ((uint32_t)e[64] << 24) | ((uint32_t)e[65] << 16) |
                        ((uint32_t)e[66] << 8) | e[67];
        uint32_t owner = ((uint32_t)e[68] << 24) | ((uint32_t)e[69] << 16) |
                         ((uint32_t)e[70] << 8) | e[71];
        console_write_text("  ");
        console_write_bytes((const char *)e, length);
        for (uint32_t pad = length; pad < 32U; ++pad) console_write_bytes(" ", 1);
        console_write_text(" ");
        console_write_u32(size);
        console_write_text(" bytes  ");
        if (owner == 0) console_write_text("*SYSTEM");
        else console_write_owner(owner, 0);
        console_write_text("\n");
    }
    uint32_t files = 0, bytes = 0, free_sectors = 0;
    stream_file_usage(&files, &bytes, &free_sectors);
    console_write_u32(files);
    console_write_text(" stream file(s) on the system, ");
    console_write_u32(free_sectors / 2U);
    console_write_text(" KiB free.\n");
}

static void command_display_stream_file(uint32_t user_id, const char *arguments)
{
    char name[STREAM_FILE_NAME_BYTES];
    uint32_t length = stream_name_argument(&arguments, name, "Usage: DSPSTMF name\n");
    if (length == 0) return;
    int size = stream_file_size(user_id, name, length);
    if (size < 0) {
        stream_failure(size, "Stream file not readable.\n");
        return;
    }
    uint32_t offset = 0;
    int last = '\n';
    while (offset < (uint32_t)size) {
        int got = stream_file_read(user_id, name, length, offset, stream_buffer,
                                   sizeof(stream_buffer));
        if (got <= 0) {
            stream_failure(got < 0 ? got : -5, "Stream file read failed.\n");
            return;
        }
        /* A program or library would fill the screen with binary bytes. */
        for (int i = 0; offset == 0 && i < got; ++i)
            if (stream_buffer[i] == 0) {
                console_failure(OPEN400I_MSG_INPUT,
                                "That stream file is not text (a program, library or other binary\n"
                                "  data); DSPSTMF shows text files only. WRKSTMF shows its size.\n");
                return;
            }
        console_write_bytes((const char *)stream_buffer, (uint32_t)got);
        last = stream_buffer[got - 1];
        offset += (uint32_t)got;
    }
    if (last != '\n') console_write_bytes("\n", 1);
    command_completed = 1;
}

static void command_delete_stream_file(uint32_t user_id, const char *arguments)
{
    char name[STREAM_FILE_NAME_BYTES];
    uint32_t length = stream_name_argument(&arguments, name, "Usage: DLTSTMF name\n");
    if (length == 0) return;
    int result = stream_file_delete(user_id, name, length);
    if (result < 0) {
        stream_failure(result, "Stream file not deleted.\n");
        return;
    }
    command_completed = 1;
    console_write_text("Stream file deleted.\n");
}

/* Lines of the editor text: line n (from 1) starts at the returned offset. */
static uint32_t stream_edit_line_count(uint32_t size)
{
    uint32_t lines = 0;
    for (uint32_t i = 0; i < size; ++i)
        if (stream_buffer[i] == '\n') ++lines;
    if (size != 0 && stream_buffer[size - 1U] != '\n') ++lines;
    return lines;
}

static uint32_t stream_edit_line_offset(uint32_t size, uint32_t line)
{
    uint32_t offset = 0;
    for (uint32_t n = 1; n < line && offset < size; ++offset)
        if (stream_buffer[offset] == '\n') ++n;
    return offset;
}

static uint32_t stream_edit_number(const char **cursor)
{
    const char *p = *cursor;
    while (*p == ' ') ++p;
    uint32_t value = 0;
    while (*p >= '0' && *p <= '9' && value < 1000000U) value = value * 10U + (uint32_t)(*p++ - '0');
    *cursor = p;
    return value;
}

/* Inserts the line `text` before line `line` (lines + 1 appends). */
static int stream_edit_insert(uint32_t *size, uint32_t line, const char *text, uint32_t length)
{
    if (*size != 0 && stream_buffer[*size - 1U] != '\n') {
        if (*size + 1U > STREAM_EDIT_BYTES) return 0;
        stream_buffer[(*size)++] = '\n';
    }
    if (*size + length + 1U > STREAM_EDIT_BYTES) return 0;
    uint32_t at = stream_edit_line_offset(*size, line);
    for (uint32_t i = *size; i > at; --i) stream_buffer[i - 1U + length + 1U] = stream_buffer[i - 1U];
    for (uint32_t i = 0; i < length; ++i) stream_buffer[at + i] = (uint8_t)text[i];
    stream_buffer[at + length] = '\n';
    *size += length + 1U;
    return 1;
}

static void stream_edit_delete(uint32_t *size, uint32_t first, uint32_t last)
{
    uint32_t from = stream_edit_line_offset(*size, first);
    uint32_t to = stream_edit_line_offset(*size, last + 1U);
    for (uint32_t i = to; i < *size; ++i) stream_buffer[from + i - to] = stream_buffer[i];
    *size -= to - from;
}

static void stream_edit_list(uint32_t size, uint32_t first, uint32_t count)
{
    uint32_t lines = stream_edit_line_count(size);
    if (lines == 0) {
        console_write_text("(empty)\n");
        return;
    }
    if (first == 0) first = 1;
    for (uint32_t n = first; n <= lines && n < first + count; ++n) {
        uint32_t start = stream_edit_line_offset(size, n);
        uint32_t end = start;
        while (end < size && stream_buffer[end] != '\n') ++end;
        char number[8];
        uint32_t digits = 0, value = n;
        do {
            number[digits++] = (char)('0' + value % 10U);
            value /= 10U;
        } while (value != 0 && digits < 7U);
        for (uint32_t pad = digits; pad < 4U; ++pad) console_write_bytes(" ", 1);
        while (digits != 0) console_write_bytes(&number[--digits], 1);
        console_write_text("  ");
        console_write_bytes((const char *)stream_buffer + start, end - start);
        console_write_text("\n");
    }
}

/* Reads lines until one holding only "." and inserts them before `line`. */
static void stream_edit_input(uint32_t *size, uint32_t line, int *changed)
{
    static char text[192];
    console_write_text("Enter lines; a line with only . ends.\n");
    for (;;) {
        console_write_text("Input> ");
        uint32_t length = console_read_reply(text, sizeof(text));
        if (length == 1U && text[0] == '.') return;
        if (!stream_edit_insert(size, line, text, length)) {
            console_failure(OPEN400I_MSG_FULL, "The editor holds at most 64 KiB.\n");
            return;
        }
        ++line;
        *changed = 1;
    }
}

static void command_edit_stream_file(uint32_t user_id, const char *arguments)
{
    char name[STREAM_FILE_NAME_BYTES];
    uint32_t length = stream_name_argument(&arguments, name, "Usage: EDTSTMF name\n");
    if (length == 0) return;
    uint32_t size = 0;
    int existing = stream_file_size(user_id, name, length);
    if (existing >= 0) {
        if ((uint32_t)existing > STREAM_EDIT_BYTES) {
            console_failure(OPEN400I_MSG_TOOLONG, "The editor holds at most 64 KiB.\n");
            return;
        }
        int got = stream_file_read(user_id, name, length, 0, stream_buffer, STREAM_EDIT_BYTES);
        if (got != existing) {
            stream_failure(got < 0 ? got : -5, "Stream file read failed.\n");
            return;
        }
        size = (uint32_t)got;
    } else if (existing != -2) {
        stream_failure(existing, "Stream file not readable.\n");
        return;
    }
    console_write_text(existing >= 0 ? "Editing " : "New stream file ");
    console_write_text(name);
    console_write_text(": ");
    console_write_u32(stream_edit_line_count(size));
    console_write_text(" line(s). Enter H for the editor commands.\n");
    int changed = 0;
    static char line[192];
    for (;;) {
        console_write_text("EDTSTMF> ");
        uint32_t used = console_read_command(line, sizeof(line));
        if (used == 0) continue;
        char op = line[0];
        if (op >= 'a' && op <= 'z') op = (char)(op - 'a' + 'A');
        const char *rest = line + 1;
        uint32_t lines = stream_edit_line_count(size);
        if (op == 'H' || op == '?') {
            console_write_text(
                "  L [n]      list 20 lines from line n (default 1)\n"
                "  A          add lines at the end\n"
                "  I n        insert lines before line n\n"
                "  R n        replace line n with the next line you type\n"
                "  D n [m]    delete line n, or lines n to m\n"
                "  S          save; X save and leave; Q leave without saving\n");
        } else if (op == 'L') {
            stream_edit_list(size, stream_edit_number(&rest), 20U);
        } else if (op == 'A') {
            stream_edit_input(&size, lines + 1U, &changed);
        } else if (op == 'I' || op == 'R' || op == 'D') {
            uint32_t first = stream_edit_number(&rest);
            uint32_t last = op == 'D' ? stream_edit_number(&rest) : 0;
            if (last == 0) last = first;
            if (first == 0 || first > lines + (op == 'I' ? 1U : 0U) || last < first || last > lines + (op == 'I' ? 1U : 0U)) {
                console_failure(OPEN400I_MSG_INPUT, "No such line.\n");
                continue;
            }
            if (op == 'I') {
                stream_edit_input(&size, first, &changed);
            } else if (op == 'D') {
                stream_edit_delete(&size, first, last);
                changed = 1;
            } else {
                static char text[192];
                console_write_text("Input> ");
                uint32_t text_length = console_read_reply(text, sizeof(text));
                stream_edit_delete(&size, first, first);
                if (!stream_edit_insert(&size, first, text, text_length))
                    console_failure(OPEN400I_MSG_FULL, "The editor holds at most 64 KiB.\n");
                changed = 1;
            }
        } else if (op == 'S' || op == 'X') {
            int result = stream_file_write(user_id, name, length, stream_buffer, size);
            if (result < 0) {
                stream_failure(result, "Stream file not saved.\n");
                continue;
            }
            changed = 0;
            command_completed = 1;
            console_write_text("Saved ");
            console_write_u32(size);
            console_write_text(" bytes.\n");
            if (op == 'X') return;
        } else if (op == 'Q') {
            if (changed) console_write_text("Changes not saved.\n");
            return;
        } else {
            console_failure(OPEN400I_MSG_INPUT, "Unknown editor command; H lists them.\n");
        }
    }
}

/* Copies the value of KEYWORD(value) from `arguments`; 0 if absent or too long. */
static uint32_t keyword_value(const char *arguments, const char *keyword, char *out,
                              uint32_t capacity)
{
    uint32_t key_length = 0;
    while (keyword[key_length] != '\0') ++key_length;
    for (const char *p = arguments; *p != '\0'; ++p) {
        if (p != arguments && p[-1] != ' ') continue;
        uint32_t i = 0;
        while (i < key_length) {
            char a = p[i];
            if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
            if (a != keyword[i]) break;
            ++i;
        }
        if (i != key_length || p[i] != '(') continue;
        const char *v = p + i + 1;
        uint32_t length = 0;
        while (v[length] != '\0' && v[length] != ')') {
            if (length + 1U >= capacity) return 0;
            out[length] = v[length];
            ++length;
        }
        if (v[length] != ')') return 0;
        out[length] = '\0';
        return length;
    }
    return 0;
}

/* NAME.PGM for a program name of 1-10 letters, digits or _; 0 if not valid. */
static uint32_t stream_program_file(const char *program, char file[STREAM_FILE_NAME_BYTES])
{
    uint32_t length = 0;
    while (program[length] != '\0') {
        char c = program[length];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') || length >= 10U)
            return 0;
        file[length++] = c;
    }
    if (length == 0) return 0;
    file[length++] = '.';
    file[length++] = 'P';
    file[length++] = 'G';
    file[length++] = 'M';
    file[length] = '\0';
    return length;
}

/*
 * CRTBNDC PGM(NAME) SRCSTMF(file): selects the catalog program OCC with the
 * parameters -o NAME.PGM file and a 300-second limit. Returns the
 * selection for boot_menu_select_program, or -1 after a message.
 */
static int command_create_c_program(const char *arguments,
                                    const struct open400i_program_entry *programs,
                                    uint32_t program_count)
{
    static const char usage[] = "Usage: CRTBNDC PGM(name) SRCSTMF(file)\n";
    char program[16], source[STREAM_FILE_NAME_BYTES], output[STREAM_FILE_NAME_BYTES];
    if (keyword_value(arguments, "PGM", program, sizeof(program)) == 0 ||
        keyword_value(arguments, "SRCSTMF", source, sizeof(source)) == 0) {
        console_failure(OPEN400I_MSG_INPUT, usage);
        return -1;
    }
    uint32_t output_length = stream_program_file(program, output);
    if (output_length == 0) {
        console_failure(OPEN400I_MSG_INPUT, "Program names have 1-10 of A-Z, 0-9 and _.\n");
        return -1;
    }
    uint32_t source_length = 0;
    while (source[source_length] != '\0') ++source_length;
    if (source_length >= OPEN400I_PARAMETER_MAX_BYTES ||
        !stream_file_name_valid(source, source_length)) {
        console_failure(OPEN400I_MSG_INPUT,
                        "SRCSTMF names a stream file of up to 31 characters.\n");
        return -1;
    }
    uint32_t index = program_count;
    for (uint32_t i = 0; i < program_count; ++i)
        if (command_equals(programs[i].name, "OCC")) index = i;
    if (index == program_count) {
        console_failure(OPEN400I_MSG_NOTFOUND,
                        "The C compiler (catalog program OCC) is not on this disk.\n");
        return -1;
    }
    user_program_clear_parameters();
    (void)user_program_add_parameter("-o", 2);
    (void)user_program_add_parameter(output, output_length);
    (void)user_program_add_parameter(source, source_length);
    open400i_job_time_limit_seconds = 300;
    console_write_text("Compiling ");
    console_write_text(source);
    console_write_text(" into program ");
    console_write_bytes(output, output_length - 4U);
    console_write_text(" (stream file ");
    console_write_text(output);
    console_write_text(").\n");
    return (int)index + 1;
}

/*
 * CRTBNDCBL PGM(NAME) SRCSTMF(file.cob) (2026-12-07): compiles COBOL in two
 * jobs. Step 1 runs GnuCOBOL's cobc (stream file COBC.PGM) with -x -C, which
 * writes NAME.c (and NAME.c.h, NAME.c.l.h). When it ends with status 0,
 * step 2 starts by itself: the catalog program OCC with -o NAME.PGM NAME.c
 * cobol/cobol.lst (the include path and the libcob and GMP libraries).
 */
static int cobol_step_pending;
static int compile_language; /* 0 COBOL, 1 RPG (CRTBNDRPG) */
static char cobol_program_file[STREAM_FILE_NAME_BYTES];
static uint32_t cobol_program_file_length;
static char cobol_c_file[STREAM_FILE_NAME_BYTES];
static uint32_t cobol_c_file_length;

static int command_create_cobol_program(const char *arguments, uint32_t user_id,
                                        const struct open400i_program_entry *programs,
                                        uint32_t program_count)
{
    static const char usage[] = "Usage: CRTBNDCBL PGM(name) SRCSTMF(file) [DEBUG(*YES)]\n";
    char program[16], source[STREAM_FILE_NAME_BYTES], debug[8];
    if (keyword_value(arguments, "PGM", program, sizeof(program)) == 0 ||
        keyword_value(arguments, "SRCSTMF", source, sizeof(source)) == 0) {
        console_failure(OPEN400I_MSG_INPUT, usage);
        return -1;
    }
    /* DEBUG(*YES) (2026-12-10): cobc -debug, its run-time checks
     * (subscripts, numeric data, ...); an error then names the source line,
     * the item and the last statement. */
    int debug_on = keyword_value(arguments, "DEBUG", debug, sizeof(debug)) != 0;
    if (debug_on && !command_equals(debug, "*YES") && !command_equals(debug, "*NO")) {
        console_failure(OPEN400I_MSG_INPUT, "DEBUG takes *YES or *NO.\n");
        return -1;
    }
    debug_on = debug_on && command_equals(debug, "*YES");
    cobol_program_file_length = stream_program_file(program, cobol_program_file);
    if (cobol_program_file_length == 0) {
        console_failure(OPEN400I_MSG_INPUT, "Program names have 1-10 of A-Z, 0-9 and _.\n");
        return -1;
    }
    uint32_t source_length = 0;
    while (source[source_length] != '\0') ++source_length;
    if (source_length >= OPEN400I_PARAMETER_MAX_BYTES ||
        !stream_file_name_valid(source, source_length)) {
        console_failure(OPEN400I_MSG_INPUT,
                        "SRCSTMF names a stream file of up to 31 characters.\n");
        return -1;
    }
    uint32_t occ_index = program_count;
    for (uint32_t i = 0; i < program_count; ++i)
        if (command_equals(programs[i].name, "OCC")) occ_index = i;
    if (occ_index == program_count || stream_file_size(user_id, "COBC.PGM", 8U) <= 0 ||
        stream_file_size(user_id, "cobol/cobol.lst", 15U) <= 0) {
        console_failure(OPEN400I_MSG_NOTFOUND,
                        "COBOL is not installed on this disk (needs OCC, COBC.PGM and cobol/).\n");
        return -1;
    }
    /* NAME.c: the program name, then .c (the C that cobc writes). */
    uint32_t base = cobol_program_file_length - 4U;
    for (uint32_t i = 0; i < base; ++i) cobol_c_file[i] = cobol_program_file[i];
    cobol_c_file[base] = '.';
    cobol_c_file[base + 1U] = 'c';
    cobol_c_file[base + 2U] = '\0';
    cobol_c_file_length = base + 2U;
    char output_option[STREAM_FILE_NAME_BYTES];
    output_option[0] = '-';
    output_option[1] = 'o';
    for (uint32_t i = 0; i <= cobol_c_file_length; ++i) output_option[2U + i] = cobol_c_file[i];
    user_program_clear_parameters();
    /* At most 4 parameters: with DEBUG, -x and -C go together. */
    if (debug_on) {
        (void)user_program_add_parameter("-xC", 3);
        (void)user_program_add_parameter("-debug", 6);
    } else {
        (void)user_program_add_parameter("-x", 2);
        (void)user_program_add_parameter("-C", 2);
    }
    (void)user_program_add_parameter(output_option, cobol_c_file_length + 2U);
    (void)user_program_add_parameter(source, source_length);
    stream_program_call_name[0] = 'C';
    stream_program_call_name[1] = 'O';
    stream_program_call_name[2] = 'B';
    stream_program_call_name[3] = 'C';
    stream_program_call_name[4] = '\0';
    open400i_job_time_limit_seconds = 300;
    cobol_step_pending = 1;
    compile_language = 0;
    console_write_text("Compiling ");
    console_write_text(source);
    console_write_text(" into program ");
    console_write_bytes(cobol_program_file, base);
    console_write_text(", step 1 of 2: cobc translates the COBOL into ");
    console_write_text(cobol_c_file);
    console_write_text(".\n");
    return STREAM_PROGRAM_SELECTION;
}

/*
 * CRTBNDRPG PGM(NAME) SRCSTMF(file.rpgle) (2026-12-07): compiles Open400i
 * RPG in two jobs, like CRTBNDCBL. Step 1 runs rpgc (stream file RPGC.PGM)
 * with -oNAME.c (the program name comes from it); step 2 is OCC with -o NAME.PGM NAME.c rpg/rpg.lst
 * (the include path and rpg/librpg.a). compile_language says which
 * compiler step 1 ran.
 */
static int command_create_rpg_program(const char *arguments, uint32_t user_id,
                                      const struct open400i_program_entry *programs,
                                      uint32_t program_count)
{
    static const char usage[] = "Usage: CRTBNDRPG PGM(name) SRCSTMF(file)\n";
    char program[16], source[STREAM_FILE_NAME_BYTES];
    if (keyword_value(arguments, "PGM", program, sizeof(program)) == 0 ||
        keyword_value(arguments, "SRCSTMF", source, sizeof(source)) == 0) {
        console_failure(OPEN400I_MSG_INPUT, usage);
        return -1;
    }
    cobol_program_file_length = stream_program_file(program, cobol_program_file);
    if (cobol_program_file_length == 0) {
        console_failure(OPEN400I_MSG_INPUT, "Program names have 1-10 of A-Z, 0-9 and _.\n");
        return -1;
    }
    uint32_t source_length = 0;
    while (source[source_length] != '\0') ++source_length;
    if (source_length >= OPEN400I_PARAMETER_MAX_BYTES ||
        !stream_file_name_valid(source, source_length)) {
        console_failure(OPEN400I_MSG_INPUT,
                        "SRCSTMF names a stream file of up to 31 characters.\n");
        return -1;
    }
    uint32_t occ_index = program_count;
    for (uint32_t i = 0; i < program_count; ++i)
        if (command_equals(programs[i].name, "OCC")) occ_index = i;
    if (occ_index == program_count || stream_file_size(user_id, "RPGC.PGM", 8U) <= 0 ||
        stream_file_size(user_id, "rpg/rpg.lst", 11U) <= 0) {
        console_failure(OPEN400I_MSG_NOTFOUND,
                        "RPG is not installed on this disk (needs OCC, RPGC.PGM and rpg/).\n");
        return -1;
    }
    uint32_t base = cobol_program_file_length - 4U;
    for (uint32_t i = 0; i < base; ++i) cobol_c_file[i] = cobol_program_file[i];
    cobol_c_file[base] = '.';
    cobol_c_file[base + 1U] = 'c';
    cobol_c_file[base + 2U] = '\0';
    cobol_c_file_length = base + 2U;
    /* -oNAME.c: rpgc takes the program name from the output file name. */
    char output_option[STREAM_FILE_NAME_BYTES];
    output_option[0] = '-';
    output_option[1] = 'o';
    for (uint32_t i = 0; i <= cobol_c_file_length; ++i) output_option[2U + i] = cobol_c_file[i];
    user_program_clear_parameters();
    (void)user_program_add_parameter(output_option, cobol_c_file_length + 2U);
    (void)user_program_add_parameter(source, source_length);
    stream_program_call_name[0] = 'R';
    stream_program_call_name[1] = 'P';
    stream_program_call_name[2] = 'G';
    stream_program_call_name[3] = 'C';
    stream_program_call_name[4] = '\0';
    open400i_job_time_limit_seconds = 300;
    cobol_step_pending = 1;
    compile_language = 1;
    console_write_text("Compiling ");
    console_write_text(source);
    console_write_text(" into program ");
    console_write_bytes(cobol_program_file, base);
    console_write_text(", step 1 of 2: rpgc translates the RPG into ");
    console_write_text(cobol_c_file);
    console_write_text(".\n");
    return STREAM_PROGRAM_SELECTION;
}

/*
 * CRTSQLCBL / CRTSQLRPG PGM(NAME) SRCSTMF(file) (2026-12-07): COBOL or RPG
 * with embedded SQL, in three jobs. Step 1 runs the SQL precompiler
 * (stream file SQLPRE.PGM, languages/sql), which writes NAME-sql.cob or
 * NAME-sql.rpgle with each EXEC SQL turned into a call; steps 2 and 3 are
 * those of CRTBNDCBL or CRTBNDRPG on that file.
 */
static int sql_step; /* 1 after sqlpre was started, 2 after the compiler */
static char sql_source[STREAM_FILE_NAME_BYTES];
static uint32_t sql_source_length;

static int command_create_sql_program(const char *arguments, uint32_t user_id,
                                      const struct open400i_program_entry *programs,
                                      uint32_t program_count, int rpg)
{
    char program[16], source[STREAM_FILE_NAME_BYTES];
    if (keyword_value(arguments, "PGM", program, sizeof(program)) == 0 ||
        keyword_value(arguments, "SRCSTMF", source, sizeof(source)) == 0) {
        console_failure(OPEN400I_MSG_INPUT, rpg ? "Usage: CRTSQLRPG PGM(name) SRCSTMF(file)\n"
                                                : "Usage: CRTSQLCBL PGM(name) SRCSTMF(file)\n");
        return -1;
    }
    cobol_program_file_length = stream_program_file(program, cobol_program_file);
    if (cobol_program_file_length == 0) {
        console_failure(OPEN400I_MSG_INPUT, "Program names have 1-10 of A-Z, 0-9 and _.\n");
        return -1;
    }
    uint32_t source_length = 0;
    while (source[source_length] != '\0') ++source_length;
    if (source_length >= OPEN400I_PARAMETER_MAX_BYTES ||
        !stream_file_name_valid(source, source_length)) {
        console_failure(OPEN400I_MSG_INPUT,
                        "SRCSTMF names a stream file of up to 31 characters.\n");
        return -1;
    }
    uint32_t occ_index = program_count;
    for (uint32_t i = 0; i < program_count; ++i)
        if (command_equals(programs[i].name, "OCC")) occ_index = i;
    int compiler_there = rpg ? stream_file_size(user_id, "RPGC.PGM", 8U) > 0 &&
                                   stream_file_size(user_id, "rpg/rpg.lst", 11U) > 0
                             : stream_file_size(user_id, "COBC.PGM", 8U) > 0 &&
                                   stream_file_size(user_id, "cobol/cobol.lst", 15U) > 0;
    if (occ_index == program_count || !compiler_there ||
        stream_file_size(user_id, "SQLPRE.PGM", 10U) <= 0) {
        console_failure(OPEN400I_MSG_NOTFOUND,
                        rpg ? "SQL for RPG is not installed on this disk (needs OCC, SQLPRE.PGM, RPGC.PGM and rpg/).\n"
                            : "SQL for COBOL is not installed on this disk (needs OCC, SQLPRE.PGM, COBC.PGM and cobol/).\n");
        return -1;
    }
    uint32_t base = cobol_program_file_length - 4U;
    for (uint32_t i = 0; i < base; ++i) cobol_c_file[i] = cobol_program_file[i];
    cobol_c_file[base] = '.';
    cobol_c_file[base + 1U] = 'c';
    cobol_c_file[base + 2U] = '\0';
    cobol_c_file_length = base + 2U;
    /* NAME-sql.cob or NAME-sql.rpgle: the precompiled source. */
    const char *suffix = rpg ? "-sql.rpgle" : "-sql.cob";
    sql_source_length = 0;
    for (uint32_t i = 0; i < base; ++i) sql_source[sql_source_length++] = cobol_program_file[i];
    for (uint32_t i = 0; suffix[i] != '\0'; ++i) sql_source[sql_source_length++] = suffix[i];
    sql_source[sql_source_length] = '\0';
    user_program_clear_parameters();
    /* A program gets at most OPEN400I_PARAMETER_MAX (4) parameters. */
    (void)user_program_add_parameter(rpg ? "-lrpg" : "-lcobol", rpg ? 5U : 7U);
    (void)user_program_add_parameter("-o", 2);
    (void)user_program_add_parameter(sql_source, sql_source_length);
    (void)user_program_add_parameter(source, source_length);
    stream_program_call_name[0] = 'S';
    stream_program_call_name[1] = 'Q';
    stream_program_call_name[2] = 'L';
    stream_program_call_name[3] = 'P';
    stream_program_call_name[4] = 'R';
    stream_program_call_name[5] = 'E';
    stream_program_call_name[6] = '\0';
    open400i_job_time_limit_seconds = 300;
    cobol_step_pending = 1;
    compile_language = rpg;
    sql_step = 1;
    console_write_text("Compiling ");
    console_write_text(source);
    console_write_text(" into program ");
    console_write_bytes(cobol_program_file, base);
    console_write_text(", step 1 of 3: sqlpre turns the embedded SQL into calls in ");
    console_write_text(sql_source);
    console_write_text(".\n");
    return STREAM_PROGRAM_SELECTION;
}

/* Step 2 of CRTSQLCBL / CRTSQLRPG, after sqlpre ended: cobc or rpgc. */
static int sql_compile_step(void)
{
    sql_step = 2;
    if (!open400i_user_exit_valid || open400i_user_exit_status != 0) {
        sql_step = 0;
        cobol_step_pending = 0;
        console_failure(OPEN400I_MSG_STORAGE,
                        "SQL precompile failed in sqlpre: see its messages above.\n");
        return -1;
    }
    char output_option[STREAM_FILE_NAME_BYTES];
    output_option[0] = '-';
    output_option[1] = 'o';
    for (uint32_t i = 0; i <= cobol_c_file_length; ++i) output_option[2U + i] = cobol_c_file[i];
    user_program_clear_parameters();
    if (compile_language == 0) {
        (void)user_program_add_parameter("-x", 2);
        (void)user_program_add_parameter("-C", 2);
    }
    (void)user_program_add_parameter(output_option, cobol_c_file_length + 2U);
    (void)user_program_add_parameter(sql_source, sql_source_length);
    const char *name = compile_language == 1 ? "RPGC" : "COBC";
    for (uint32_t i = 0; i < 5U; ++i) stream_program_call_name[i] = name[i];
    open400i_job_time_limit_seconds = 300;
    cobol_step_pending = 1;
    console_write_text(compile_language == 1 ? "Step 2 of 3: rpgc translates " : "Step 2 of 3: cobc translates ");
    console_write_text(sql_source);
    console_write_text(" into ");
    console_write_text(cobol_c_file);
    console_write_text(".\n");
    return STREAM_PROGRAM_SELECTION;
}

static int cobol_next_step(const struct open400i_program_entry *programs,
                           uint32_t program_count);

/*
 * A compile command as a script step (2026-12-10), so SBMJOB SCRIPT can
 * compile in batch: the same steps as on the command line (CRTBNDC,
 * CRTBNDCBL, CRTBNDRPG, CRTSQLCBL, CRTSQLRPG), each program run here, one
 * after the other, inside the script's job. Returns SCRIPT_NOT_COMPILE when
 * `command` is no compile command, 0 when the program was made, or a
 * SCRIPT_ stop reason.
 */
static int script_compile(uint32_t user_id, const char *command,
                          const struct open400i_program_entry *programs,
                          uint32_t program_count)
{
    const char *arguments;
    int selection;
    if ((arguments = command_argument(command, "CRTSQLRPG")) != 0)
        selection = command_create_sql_program(arguments, user_id, programs, program_count, 1);
    else if ((arguments = command_argument(command, "CRTSQLCBL")) != 0)
        selection = command_create_sql_program(arguments, user_id, programs, program_count, 0);
    else if ((arguments = command_argument(command, "CRTBNDRPG")) != 0)
        selection = command_create_rpg_program(arguments, user_id, programs, program_count);
    else if ((arguments = command_argument(command, "CRTBNDCBL")) != 0)
        selection = command_create_cobol_program(arguments, user_id, programs, program_count);
    else if ((arguments = command_argument(command, "CRTBNDC")) != 0)
        selection = command_create_c_program(arguments, programs, program_count);
    else
        return SCRIPT_NOT_COMPILE;
    if (selection <= 0) return SCRIPT_CALL_FAILED;
    uint32_t saved_limit = open400i_job_time_limit_seconds;
    /* A failed compile stops the job like a failed CALL (MONMSG can catch it). */
    int result = SCRIPT_CALL_FAILED;
    while (selection > 0) {
        uint8_t *image = (uint8_t *)OPEN400I_PROGRAM_STAGING;
        uint64_t size = 0;
        if (selection == STREAM_PROGRAM_SELECTION) {
            char file[STREAM_FILE_NAME_BYTES];
            uint32_t file_length = stream_program_file(stream_program_call_name, file);
            int read = file_length == 0 ? -22 :
                stream_file_read(user_id, file, file_length, 0, image, (uint32_t)OPEN400I_PROGRAM_MAX);
            int whole = file_length == 0 ? -22 : stream_file_size(user_id, file, file_length);
            if (read <= 0 || read != whole) {
                console_failure(OPEN400I_MSG_STORAGE, "Compiler stream file not loaded.\n");
                break;
            }
            size = (uint64_t)read;
        } else if (vscsi_load_program((uint32_t)selection - 1U, image, OPEN400I_PROGRAM_MAX, &size) != 0) {
            console_failure(OPEN400I_MSG_STORAGE, "Program load failed.\n");
            break;
        }
        int run_status = user_program_run(image, size);
        if (!open400i_user_cleanup_ok) {
            console_write_text("Program cleanup failed; stopping the system.\n");
            result = SCRIPT_CLEANUP_FAILED;
            break;
        }
        if (!cobol_step_pending) {
            /* The last step: the program file is made when it ended well. */
            if (!open400i_user_exit_valid || open400i_user_exit_status != 0 || run_status != 0) {
                console_failure(OPEN400I_MSG_CALL, "Compile failed: see the messages above.\n");
            } else {
                console_write_text("Compile step finished.\n");
                result = 0;
            }
            break;
        }
        selection = cobol_next_step(programs, program_count);
    }
    cobol_step_pending = 0;
    sql_step = 0;
    user_program_clear_parameters();
    open400i_job_time_limit_seconds = saved_limit;
    return result;
}

/* Step 2 of CRTBNDCBL, after cobc ended: OCC, or a message when cobc failed. */
static int cobol_next_step(const struct open400i_program_entry *programs,
                           uint32_t program_count)
{
    cobol_step_pending = 0;
    if (sql_step == 1) return sql_compile_step();
    int three_steps = sql_step == 2;
    sql_step = 0;
    if (!open400i_user_exit_valid || open400i_user_exit_status != 0) {
        if (compile_language == 1)
            console_failure(OPEN400I_MSG_STORAGE,
                            "RPG compile failed in rpgc: see its messages above.\n");
        else
            console_failure(OPEN400I_MSG_STORAGE,
                            "COBOL compile failed in cobc: see its messages above.\n");
        return -1;
    }
    for (uint32_t i = 0; i < program_count; ++i) {
        if (!command_equals(programs[i].name, "OCC")) continue;
        user_program_clear_parameters();
        (void)user_program_add_parameter("-o", 2);
        (void)user_program_add_parameter(cobol_program_file, cobol_program_file_length);
        (void)user_program_add_parameter(cobol_c_file, cobol_c_file_length);
        if (compile_language == 1)
            (void)user_program_add_parameter("rpg/rpg.lst", 11);
        else
            (void)user_program_add_parameter("cobol/cobol.lst", 15);
        open400i_job_time_limit_seconds = 300;
        console_write_text(three_steps ? "Step 3 of 3: occ compiles " : "Step 2 of 2: occ compiles ");
        console_write_text(cobol_c_file);
        console_write_text(" into ");
        console_write_text(cobol_program_file);
        console_write_text(".\n");
        return (int)i + 1;
    }
    return -1;
}

static int boot_menu_select_program(
    const struct open400i_program_entry *programs, uint32_t program_count,
    uint32_t user_id);

/*
 * Separate sessions (2026-12-14, stage 1 of plan M5's separate remote
 * sessions). A telnet client on TCP port 2424 gets a session of its own:
 * its own sign-on, profile, command line, messages and job number, on its
 * own kernel stack (a fiber, as for RUNJOB *ALL MAXACT). Up to
 * NET_SESSION_SLOTS at once. Port 23 and port 5250 still share the main
 * console. Sessions take turns: one runs while the others wait at the
 * sign-on prompt, the command prompt (not the menus) or a SNDUSRMSG
 * inquiry; a session busy with a command holds the others until it
 * reaches such a wait. Programs (CALL, the compiles, program jobs) run on
 * the main console only, until jobs run side by side. SIGNOFF ends the
 * session and closes the connection. Session state that lives in kernel
 * globals moves in and out of session_contexts on each switch
 * (session_state_move), with the script interpreter's state.
 */
#define SESSION_STACK_BYTES 65536U
#define SESSION_CONTEXT_BYTES 8192U
#define SESSION_FREE 0U
#define SESSION_NEW 1U
#define SESSION_RUNNING 2U
#define SESSION_DONE 3U

static uint8_t session_stacks[NET_SESSION_SLOTS + 1U][SESSION_STACK_BYTES] __attribute__((aligned(16)));
static uint8_t session_contexts[NET_SESSION_SLOTS + 1U][SESSION_CONTEXT_BYTES];
static uint64_t session_sp[NET_SESSION_SLOTS + 1U];
static uint64_t session_main_sp;
static uint32_t session_state[NET_SESSION_SLOTS + 1U];
static uint32_t sessions_started, sessions_switches;
static const struct open400i_program_entry *session_programs;
static uint32_t session_program_count;
static uint32_t console_identity_user, console_identity_group;

/* Moves session k's own kernel state out of (save) or into the globals. */
static uint32_t session_state_move(uint32_t k, int save)
{
    context_area = session_contexts[k];
    context_limit = SESSION_CONTEXT_BYTES;
    uint32_t at = job_state_move(0, save);
    context_move(&console_session_profile, sizeof(console_session_profile), 0, &at, save);
    context_move(&signon_waiting, sizeof(signon_waiting), 0, &at, save);
    context_move(&signon_redraw, sizeof(signon_redraw), 0, &at, save);
    context_move(&signon_displays, sizeof(signon_displays), 0, &at, save);
    context_move(&menu_active, sizeof(menu_active), 0, &at, save);
    context_move(&menu_depth, sizeof(menu_depth), 0, &at, save);
    context_move(menu_stack, sizeof(menu_stack), 0, &at, save);
    context_move(&work_kind, sizeof(work_kind), 0, &at, save);
    context_move(&selected_queued_job_id, sizeof(selected_queued_job_id), 0, &at, save);
    context_move(&selected_job_is_queued, sizeof(selected_job_is_queued), 0, &at, save);
    context_move(&run_all_remaining, sizeof(run_all_remaining), 0, &at, save);
    context_move(&run_all_started, sizeof(run_all_started), 0, &at, save);
    context_move(&cobol_step_pending, sizeof(cobol_step_pending), 0, &at, save);
    context_move(&spool_capture_on, sizeof(spool_capture_on), 0, &at, save);
    context_move(&work_capture_on, sizeof(work_capture_on), 0, &at, save);
    context_move(&sql_service_idle, sizeof(sql_service_idle), 0, &at, save);
    context_move(&session_wait_ok, sizeof(session_wait_ok), 0, &at, save);
    context_move(&console_job_id, sizeof(console_job_id), 0, &at, save);
    context_move(&break_seen, sizeof(break_seen), 0, &at, save);
    context_move(&console_identity_user, sizeof(console_identity_user), 0, &at, save);
    context_move(&console_identity_group, sizeof(console_identity_group), 0, &at, save);
    return at;
}

/* The state a new session starts from. */
static void session_fresh_state(uint32_t k)
{
    for (uint32_t i = 0; i < SESSION_CONTEXT_BYTES; ++i) session_contexts[k][i] = 0;
    (void)session_state_move(k, 0); /* all zero */
    console_session_profile = -1;
    work_kind = -1;
    script_inquiry_mode = INQUIRY_REQUIRED;
    script_end_severity = SCRIPT_ENDSEV_NONE;
    console_job_id = SESSION_JOB_BASE + k;
    break_seen = break_generation;
}

static void session_prepare(uint32_t k)
{
    register uint64_t toc __asm__("r2");
    uint64_t top = ((uint64_t)(uintptr_t)(session_stacks[k] + SESSION_STACK_BYTES) - 256U) &
                   ~(uint64_t)15U;
    uint64_t frame = top - 224U;
    uint64_t *words = (uint64_t *)(uintptr_t)frame;
    for (uint32_t i = 0; i < 224U / 8U; ++i) words[i] = 0;
    words[0] = top;
    words[192U / 8U] = toc;
    words[208U / 8U] = (uint64_t)(uintptr_t)open400i_fiber_start;
    *(uint64_t *)(uintptr_t)top = 0;
    session_sp[k] = frame;
}

/* From the main console: lets session k run until it waits or ends. */
static void session_switch_to(uint32_t k)
{
    (void)session_state_move(0, 1);
    if (session_state[k] == SESSION_NEW) {
        session_fresh_state(k);
        session_starting = 1;
        session_state[k] = SESSION_RUNNING;
    } else {
        (void)session_state_move(k, 0);
    }
    session_current = k;
    tn5250_suspend(1);
    (void)user_program_set_identity(console_identity_user, console_identity_group);
    ++sessions_switches;
    open400i_fiber_switch(&session_main_sp, session_sp[k]);
    if (session_state[k] != SESSION_DONE) (void)session_state_move(k, 1);
    session_current = 0;
    tn5250_suspend(0);
    (void)session_state_move(0, 0);
    (void)user_program_set_identity(console_identity_user, console_identity_group);
}

/* Main console: start and run the sessions that have something to do.
 * Returns 1 if one ran. */
static int sessions_run(void)
{
    int ran = 0;
    static int size_checked, size_bad;
    if (!size_checked) {
        size_checked = 1;
        size_bad = session_state_move(0, 1) > SESSION_CONTEXT_BYTES;
        if (size_bad) console_write_text("Session context area too small; port 2424 is off.\n");
    }
    if (size_bad) return 0;
    for (uint32_t k = 1; k <= NET_SESSION_SLOTS; ++k) {
        uint32_t slot = NET_SERVICE_SLOTS + k - 1U;
        uint8_t ip[4];
        int event = net_service_event(slot, ip);
        if ((event & 1) && session_state[k] == SESSION_FREE && net_service_connected(slot)) {
            session_prepare(k);
            session_state[k] = SESSION_NEW;
            ++sessions_started;
        }
        if (session_state[k] == SESSION_FREE) continue;
        if (session_state[k] != SESSION_NEW && net_service_connected(slot) &&
            net_service_pending(slot) == 0 && !inquiry_reply_ready(k)) continue;
        session_switch_to(k);
        ran = 1;
        if (session_state[k] == SESSION_DONE) {
            net_service_close(slot);
            session_state[k] = SESSION_FREE;
        }
    }
    return ran;
}

/* Gives the other sessions a turn at a wait where that is safe. */
static int session_give_way(void)
{
    if (job_current < JOB_SLOTS || script_call_depth != 0) return 0;
    if (session_current == 0) return sessions_run();
    open400i_fiber_switch(&session_sp[session_current], session_main_sp);
    return 1;
}

/* The connection of the running session closed: end the session. */
static void session_input_gone(void)
{
    uint32_t k = session_current;
    if (k == 0) return;
    sql_session_end(console_job_id);
    inquiry_wait_drop_session(k);
    session_state[k] = SESSION_DONE;
    open400i_fiber_switch(&session_sp[k], session_main_sp);
    for (;;) {
    }
}

static void session_main(uint32_t k)
{
    console_write_text("Open400i separate session ");
    console_write_u32(k);
    console_write_text(" (it does not share the console; SIGNOFF ends it).\n");
    session_wait_ok = 1;
    const struct open400i_user_profile *profile = boot_menu_select_profile();
    session_wait_ok = 0;
    if (profile != 0) {
        console_identity_user = profile->user_id;
        console_identity_group = profile->group_id;
        (void)user_program_set_identity(console_identity_user, console_identity_group);
        break_seen = break_generation - 1U;
        uint32_t unread = msgq_unread(profile->user_id);
        if (unread != 0) {
            console_write_text("You have ");
            console_write_u32(unread);
            console_write_text(" new message(s). Use DSPMSG.\n");
        }
        for (;;) {
            int selection = boot_menu_select_program(session_programs, session_program_count,
                                                     profile->user_id);
            if (selection == 0) break;
            if (selection > 0) {
                console_write_text("Programs (CALL, compiles, program jobs) run on the main "
                                   "console only for now; a queued job stays queued.\n");
                user_program_clear_parameters();
                cobol_step_pending = 0;
                run_all_remaining = 0;
                selected_job_is_queued = 0;
                selected_queued_job_id = 0;
            }
        }
    }
    session_state[k] = SESSION_DONE;
    open400i_fiber_switch(&session_sp[k], session_main_sp);
    for (;;) {
    }
}

/* NETSTAT's line on separate sessions (after sessions_run, below). */
static void netstat_sessions(void)
{
    uint32_t open = 0;
    for (uint32_t k = 1; k <= NET_SESSION_SLOTS; ++k)
        if (session_state[k] != SESSION_FREE) ++open;
    console_write_text("  Separate sessions (port ");
    console_write_u32(NET_SESSION_PORT);
    console_write_text("): ");
    console_write_u32(open);
    console_write_text(" of ");
    console_write_u32(NET_SESSION_SLOTS);
    console_write_text(" in use, ");
    console_write_u32(sessions_started);
    console_write_text(" started, ");
    console_write_u32(sessions_switches);
    console_write_text(" turns\n");
}

static int boot_menu_select_program(
    const struct open400i_program_entry *programs, uint32_t program_count,
    uint32_t user_id)
{
    static const char heading[] =
        "Open400i program menu and command environment\n";
    /* Command lines up to 191 characters (long enough for one-line scripts). */
    char command[192];
    /* Static: a full listing is too large for the 16 KiB boot stack. */
    static uint8_t objects[OPEN400I_OBJECT_LIST_MAX_BYTES];
    for (;;) {
        if (spool_capture_on) spool_finish(user_id);
        selected_queued_job_id = 0;
        selected_job_is_queued = 0;
        open400i_job_time_limit_seconds = 0;
        if (cobol_step_pending) {
            int selection = cobol_next_step(programs, program_count);
            if (selection > 0) return selection;
        }
        if (run_all_remaining != 0) {
            if (job_queue_ready_count(user_id) == 0) {
                run_all_remaining = 0;
            } else {
                --run_all_remaining;
                ++run_all_started;
                int selection = job_queue_select(user_id, programs, program_count);
                if (selection == 0) run_all_remaining = 0;
                if (selection >= 0) return selection;
                continue;
            }
        }
        if (run_all_started != 0) {
            console_write_text("RUNJOB *ALL finished: ");
            console_write_u32(run_all_started);
            console_write_text(" job(s) started.\n");
            run_all_started = 0;
        }
        int from_menu = menu_active ? menu_run(command, sizeof(command)) : 0;
        if (!from_menu) {
        console_write_bytes(heading, sizeof(heading) - 1U);
        for (uint32_t i = 0; i < program_count; ++i) {
            console_write_bytes("  ", 2);
            console_write_bytes((const char[]){(char)('1' + i), ')', ' '}, 3);
            uint32_t name_length = 0;
            while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
                   programs[i].name[name_length] != '\0') ++name_length;
            console_write_bytes(programs[i].name, name_length);
            console_write_bytes("\n", 1);
        }
        static const char commands[] =
            "Commands: HELP, CRTLIB, WRKLIB, CRTOBJ, ADDLINE, DSPOBJ, WRKOBJ, WRKJOBQ, WRKJOBH, DSPJOB, SBMJOB, RUNJOB, HLDJOB, RLSJOB, ENDJOB, SNDMSG, SNDBRKMSG, DSPMSG, WRKINQ, RPYINQ, CLRMSGQ, DSPSYSSTS, DSPMSGD, WRKRPYLE, ADDRPYLE, RMVRPYLE, DSPAUDLOG, DSPTIME, DSPTIMLMT, CHGTIMLMT, ABOUT, SUPPORT, QRCODE, DSPPWDRULE, CHGPWDRULE, CHGPWD, DLTOBJ, DLTLIB, CHGOBJOWN, GRTOBJAUT, RVKOBJAUT, DSPOBJAUT, CRTAUTL, ADDAUTLE, RMVAUTLE, DSPAUTL, DLTAUTL, SAVLIB, RSTLIB, DSPSAVF, CRTPF, ADDRCD, CHGRCD, DLTRCD, DSPPFM, DSPFFD, CLRPFM, CRTLF, DSPDBR, WRKFILE, CRTDTAQ, SNDDTAQ, DSPDTAQ, CLRDTAQ, WRKDTAQ, CRTMSGF, ADDMSGD, RMVMSGD, SQL, NETSTAT, PING, WRKUSRPRF, DSPUSRPRF, CRTUSRPRF, CHGUSRPRF, DLTUSRPRF, WRKSTMF, DSPSTMF, EDTSTMF, DLTSTMF, WRKSPLF, DSPSPLF, DLTSPLF, CPYSPLF, PRTSPLF, STRPRTWTR, ENDPRTWTR, CRTBNDC, CRTBNDCBL, CRTBNDRPG, CRTSQLCBL, CRTSQLRPG, SIGNOFF\n";
        console_write_bytes(commands, sizeof(commands) - 1U);
        console_show_breaks();
        console_write_bytes("Open400i> ", 10);
        sql_service_idle = 1;
        session_wait_ok = 1;
        (void)console_read_command(command, sizeof(command));
        session_wait_ok = 0;
        sql_service_idle = 0;
        }
        if (spool_start(command) < 0) continue;
        if (command_equals(command, "MENU") || command_equals(command, "GO MAIN")) {
            work_kind = -1;
            menu_active = 1;
            menu_depth = 0;
            menu_stack[0] = 0;
            continue;
        }
        const char *help_topic = command_argument(command, "HELP");
        if (help_topic != 0 && !command_equals(command, "HELP SQL") &&
            !command_equals(command, "HELP SCRIPT") && !command_equals(command, "HELP LANGUAGES")) {
            static const char help[] =
                "CRTLIB name creates an owned library; WRKLIB lists your libraries.\n"
                "CRTOBJ library/name text creates an object; DSPOBJ library/name reads it.\n"
                "ADDLINE library/name text appends a line (for multi-line scripts).\n"
                "DLTOBJ library/name deletes an object; DLTLIB name deletes an empty library.\n"
                "CHGOBJOWN library/name profile gives an object to another profile.\n"
                "GRTOBJAUT library/name *PUBLIC|*GROUP|profile [*USE|*CHANGE] lets others read\n"
                "  it (*USE) or, for your group or that profile, also replace it\n"
                "  (*CHANGE); RVKOBJAUT library/name *PUBLIC|*GROUP|profile takes that\n"
                "  back; DSPOBJAUT shows it.\n"
                "CRTAUTL list makes an authorization list; ADDAUTLE list profile [*USE|*CHANGE],\n"
                "  RMVAUTLE list profile, DLTAUTL list, DSPAUTL [list]; GRTOBJAUT object\n"
                "  AUTL(list) secures an object with it, RVKOBJAUT object AUTL releases it.\n"
                "SAVLIB LIB(lib ...) SAVF(lib/name) saves up to 8 libraries' objects into one\n"
                "  object; RSTLIB SAVF(lib/name) [LIB(lib ...)] [RSTLIB(lib)] restores them;\n"
                "  DSPSAVF SAVF(...) lists it.\n"
                "CRTPF library/file RCDLEN(n) [KEYLEN(k)] makes a record file (keyed:\n"
                "  the first k characters are a unique key); ADDRCD file text,\n"
                "  CHGRCD file rrn text, DLTRCD file rrn, DSPPFM file, CLRPFM file.\n"
                "  Or CRTPF file FIELDS(name:A10 qty:S5) [KEYFLD(name)], DSPFFD file,\n"
                "  ADDRCD file VALUES(v1 v2 ...). KEYFLD(a b *DESCEND) keys on any fields;\n"
                "  UNIQUE(*NO) lets keys repeat.\n"
                "CRTLF library/lf PFILE(library/file) KEYFLD(a ...) [UNIQUE(*YES)] makes a\n"
                "  logical file: another key over a file's records. DSPDBR file lists them.\n"
                "WRKFILE [library] lists physical and logical files with records and keys.\n"
                "CRTDTAQ library/name MAXLEN(n) [KEYLEN(k)] makes a data queue; SNDDTAQ queue text,\n"
                "  DSPDTAQ queue, CLRDTAQ queue (scripts take entries with RCVDTAQ).\n"
                "WRKDTAQ [library] lists data queues with their entries and lengths.\n"
                "OUTPUT(*PRINT) at the end of a DSP or WRK command, HELP, SQL or CALL writes\n"
                "  its output to a spooled file instead of the screen (CALL: what the program\n"
                "  writes). WRKSPLF lists your\n"
                "  spooled files; DSPSPLF n, DLTSPLF n|*ALL, CPYSPLF n TOSTMF(name).\n"
                "PRTSPLF n prints a spooled file; STRPRTWTR prints each new one as it is\n"
                "  made, ENDPRTWTR stops that. The printer is a QEMU virtual terminal\n"
                "  that make run writes to build/printer.txt (run.sh: printer.txt).\n"
                "WRKOBJ lists readable objects with owners; WRKJOBQ lists pending jobs.\n"
                "CALL program [PARM(a 'b c')] runs a program now with up to 4 parameters.\n"
                "  A program that is not in the catalog runs from its stream file NAME.PGM.\n"
                "WRKSTMF lists stream files; DSPSTMF, DLTSTMF and EDTSTMF name display,\n"
                "  delete or edit one (EDTSTMF is a line editor; H lists its commands).\n"
                "CRTBNDC PGM(name) SRCSTMF(file.c) compiles C source into NAME.PGM.\n"
                "CRTBNDCBL PGM(name) SRCSTMF(file.cob) compiles COBOL (GnuCOBOL) into NAME.PGM.\n"
                "CRTBNDRPG PGM(name) SRCSTMF(file.rpgle) compiles Open400i RPG into NAME.PGM.\n"
                "CRTSQLCBL and CRTSQLRPG do the same for COBOL and RPG with EXEC SQL:\n"
                "  sqlpre writes NAME-sql.cob or NAME-sql.rpgle first.\n"
                "  HELP LANGUAGES says more; main menu option 10 has them all.\n"
                "  In a script, RTNVAL(&v) after PARM takes the program's result text.\n"
                "SBMJOB <name|number> queues a program; RUNJOB runs the next ready job;\n"
                "  add TIMLMT(seconds) to give the job its own time limit;\n"
                "  RUNJOB *ALL runs every ready job in order; RUNJOB *ALL MAXACT(n)\n"
                "  runs the ready script jobs with up to n (1-4) active at once.\n"
                "HLDJOB id / RLSJOB id hold or release a pending job; ENDJOB id removes it.\n"
                "SBMJOB SCRIPT library/name queues an object holding ';'-separated commands\n"
                "  (HELP SCRIPT describes the script language).\n"
                "SNDMSG TOUSR(profile|*ALL) text sends a message; DSPMSG shows yours; CLRMSGQ clears them.\n"
                "SNDBRKMSG TOUSR(profile|*ALL) text: a break message, shown at once to a signed-on profile.\n"
                "WRKJOBH lists retained logs; DSPJOB [id] displays a job log.\n"
                "CHGPWD changes your password. WRKUSRPRF lists user profiles;\n"
                "  DSPUSRPRF [name] shows one (others' only for administrators).\n"
                "DSPTIME shows the date and time (UTC, from the firmware clock).\n"
                "ABOUT tells what Open400i is and who wrote it (main menu option 8).\n"
                "SUPPORT shows how to support the project and donate (option 9).\n"
                "QRCODE text shows the text (up to 134 bytes) as a QR code.\n"
                "DSPSYSSTS shows up time, memory, profile and object counts, and limits.\n"
                "SQL statement runs a statement of the SQL subset (HELP SQL).\n"
                "NETSTAT shows the network interface; PING a.b.c.d [COUNT(1-10)] pings.\n"
                "MENU (or GO MAIN) shows the numbered menus; F3 leaves them.\n"
                "DSPMSGD lists the message IDs and severities of command failures.\n"
                "CRTMSGF lib/name makes a message file; ADDMSGD MSGID(USR0001) MSGF(lib/name)\n"
                "  MSG('Order &1 is late') [SEV(0-99)] [CHG(*YES)] adds to it, RMVMSGD MSGID() MSGF()\n"
                "  removes, DSPMSGD MSGF(lib/name) [MSGID()] lists.\n"
                "WRKRPYLE shows the system reply list, which answers inquiries of jobs\n"
                "  that ran CHGJOB INQMSGRPY(*SYSRPYL).\n"
                "WRKINQ lists the inquiries of your jobs that wait for a reply, in any\n"
                "  session; RPYINQ number reply answers one from here.\n"
                "DSPAUDLOG [n] (administrators) lists sign-ons and security changes.\n"
                "DSPTIMLMT shows how long a program may run before it is stopped.\n"
                "DSPPWDRULE shows the rules new passwords must meet.\n"
                "Security administrators: CRTUSRPRF name [GROUP n] [SECADM],\n"
                "  CHGUSRPRF name RESETPWD|ENABLE|DISABLE,\n"
                "  DLTUSRPRF name [DLTOBJ | CHGOWN profile],\n"
                "  CHGTIMLMT seconds (1-3600, kept across boots),\n"
                "  CHGPWDRULE [MINLEN(4-32)] [DIGIT(*YES|*NO)] [EXPDAYS(0-366)],\n"
                "  ADDRPYLE SEQNBR(n) MSGID(id|*ANY) [CMPDTA(text)] RPY(r|*DFT), RMVRPYLE SEQNBR(n),\n"
                "Security administrators may also DLTOBJ, DLTLIB, or CHGOBJOWN any object,\n"
                "  and WRKOBJ *ALL lists every object, including orphans.\n"
                "HELP name shows only that command's help (HELP CRTPF).\n"
                "On the menus' command line, a command name and F4 open a screen with\n"
                "  a field for each of its parameters (MENU shows the menus).\n"
                "F1 on a menu explains its options; a command name or option number\n"
                "  and F1 show that command's help. F1 on a list explains its options.\n"
                "F9 on a menu's command line brings back the commands run there, newest\n"
                "  first (the last 10).\n"
                "SIGNOFF halts.\n";
            while (*help_topic == ' ') ++help_topic;
            if (*help_topic == '\0') {
                console_write_bytes(help, sizeof(help) - 1U);
                continue;
            }
            if (help_show_command(help, sizeof(help) - 1U, help_topic) == 0) {
                static const char topics[] =
                    "No help for that. HELP lists all commands; HELP name shows one\n"
                    "command's help. Other topics: HELP SQL, HELP SCRIPT, HELP LANGUAGES.\n";
                console_write_bytes(topics, sizeof(topics) - 1U);
            }
            continue;
        }
        if (command_equals(command, "HELP SQL")) {
            static const char sql_help[] =
                "SQL statement: a small SQL subset over record files with fields.\n"
                "  CREATE TABLE lib/t (col type [PRIMARY KEY], ... [, PRIMARY KEY (cols)])\n"
                "    types CHAR(n), INT, SMALLINT, DECIMAL(p) (no places), DATE, TIME,\n"
                "    TIMESTAMP; the key is the leading columns. DROP TABLE lib/t.\n"
                "  INSERT INTO lib/t [(cols)] VALUES (v, ...) [, (v, ...)]\n"
                "  SELECT * | cols | COUNT(*) | SUM/MIN/MAX/AVG(col) FROM lib/t [WHERE ...]\n"
                "    [ORDER BY col [ASC|DESC]] [FETCH FIRST n ROWS ONLY]\n"
                "  UPDATE lib/t SET col = value | col [+|-|* n] [, ...] [WHERE ...]\n"
                "  DELETE FROM lib/t [WHERE ...]\n"
                "  WHERE: col = <> < > <= >= value or col LIKE 'a%_', joined by AND / OR.\n"
                "  BEGIN ... COMMIT | ROLLBACK: one table; SIGNOFF or job end rolls back.\n"
                "  Text is 'quoted' ('' for a quote). Not IBM i Db2: no NULL, joins,\n"
                "  GROUP BY, views or catalog.\n";
            console_write_bytes(sql_help, sizeof(sql_help) - 1U);
            continue;
        }
        if (command_equals(command, "HELP SCRIPT")) {
            static const char script_help[] =
                "Command scripts (run with SBMJOB SCRIPT library/name, then RUNJOB):\n"
                "  Steps are separated by ';' or line ends, up to 95 characters each.\n"
                "  Allowed: CALL program, SNDMSG, SNDBRKMSG, CRTLIB, CRTOBJ, ADDLINE, DSPOBJ, DLTOBJ, DLTLIB,\n"
                "    the compile commands (CRTBNDC, CRTBNDCBL, CRTBNDRPG, CRTSQLCBL, CRTSQLRPG),\n"
                "    CHGOBJOWN, WRKOBJ, WRKLIB, SBMJOB (queues a later job), and the\n"
                "    statements below.\n"
                "  DCL VAR(&name) [TYPE(*CHAR|*DEC|*LGL)] [LEN(n)] [VALUE(v)]  (16 max);\n"
                "    *DEC LEN(digits places), up to 15 digits, keeps decimal places\n"
                "  CHGVAR VAR(&name) VALUE(v)      &name in later steps is replaced;\n"
                "    for *DEC, v is an integer or a + - * / b; for *CHAR, values\n"
                "    may be joined with *CAT, *BCAT (one blank) or *TCAT\n"
                "  %SST(&name start length) in any step or value: part of a value\n"
                "  %LEN(&name): length of the value; %TRIM(&name): without blanks\n"
                "  %SCAN('text' &name): position of text in the value, or 0\n"
                "  %DAYS(d1 d2): days from date d1 to d2; %ADDDAYS(d n): date n days\n"
                "    after d (dates YYYY-MM-DD, as variables or literals)\n"
                "  *LGL: '0'/'1' or VALUE(a *EQ b); COND(&flag), COND(*NOT &flag)\n"
                "  RTVJOBA USER(&u) NBR(&n): this job's profile name and number\n"
                "  RTVTIME DATE(&d) TIME(&t): UTC date YYYY-MM-DD, time HH:MM:SS\n"
                "  RTVRCD FILE(lib/file) RRN(n)|KEY(k)|KEYGT(k) VAR(&v): read a record\n"
                "    (KEYGT: next higher key, KEYGT() the lowest; fails if none)\n"
                "    LOCK(*YES) [WAIT(s)]: hold it until changed, deleted, RLSRCD FILE()\n"
                "    or the job ends; other jobs wait to change it\n"
                "  RCVDTAQ DTAQ(lib/name) VAR(&v) [KEY(k) [ORDER(*GE)]]: take the oldest\n"
                "    (matching) entry; fails if there is none\n"
                "  SNDUSRMSG MSG(text) [MSGID(USR0001)] [VALUES(Y N)] [DFT(N)] [MSGRPY(&r)]:\n"
                "    a line for the operator; with MSGRPY, wait for a reply at the console\n"
                "  CHGJOB INQMSGRPY(*RQD|*DFT|*SYSRPYL): ask the operator, take DFT, or\n"
                "    look in the system reply list (WRKRPYLE) first\n"
                "  CHGJOB ENDSEV(0-99|*NONE): end the job when a command failure that no\n"
                "    MONMSG catches has that severity or more (DSPMSGD lists them)\n"
                "  SNDRCVF DSPF(lib/name) [FKEY(&k)] [MODE(*BLOCK)]: show a display file\n"
                "    and read its IN fields (lines TEXT r c 'text', IN var r c An|Sn,\n"
                "    OUT var r c An|Sn, each with an optional HI/RI/UL, SFL row rows file\n"
                "    [SELECT opt key]: an option field per row, Enter puts the first\n"
                "    option typed in &opt and that record's first field in &key);\n"
                "    *BLOCK: Tab/arrows move, Enter submits all; F7/F8 page the list;\n"
                "    F3/F12 end it; SNDF DSPF(lib/name) only shows it\n"
                "  DLYJOB DLY(seconds): wait 1-60 seconds\n"
                "  LABEL: step / GOTO CMDLBL(label)\n"
                "  IF COND(a *EQ b) THEN(step)     *NE *GT *LT *GE *LE; numbers compare\n"
                "    as numbers; *NOT, *AND (before *OR), *OR, and ( ) combine them\n"
                "  IF ... THEN(DO) ... ENDDO, then optional ELSE CMD(step) or\n"
                "    ELSE CMD(DO) ... ENDDO\n"
                "  DOWHILE COND(c) ... ENDDO; LEAVE and ITERATE inside the loop\n"
                "  DOUNTIL COND(c) ... ENDDO (tested after each pass)\n"
                "  DOFOR VAR(&dec) FROM(a) TO(b) [BY(c)] ... ENDDO\n"
                "  SELECT; WHEN COND(c) THEN(step|DO) ...; OTHERWISE CMD(step|DO);\n"
                "    ENDSELECT (the first WHEN that holds runs)\n"
                "  CALL program; MONMSG            continue if that CALL fails\n"
                "  RETURN: end this script now (a called script returns to its caller)\n"
                "  CALL SCRIPT lib/name [PARM(v ...)]: run another script (one level);\n"
                "    up to 4 values arrive as &P1..&P4; a &var comes back changed\n"
                "  MONMSG EXEC(step) after a CALL or object command: run step if\n"
                "    it failed\n"
                "  MONMSG MSGID(OPNnnnn ...) [EXEC(step)]: only those failures\n"
                "    (DSPMSGD lists the IDs); RCVMSG MSGID(&v) SEV(&s) gets the last one\n"
                "  Exit status: 0 ok, 1 command not allowed, 2 script unreadable,\n"
                "    3 CALL failed, 4 variable/label/IF error, 5 over 256 steps.\n"
                "  This is an Open400i learning language, not IBM i CL.\n";
            console_write_bytes(script_help, sizeof(script_help) - 1U);
            continue;
        }
        if (command_equals(command, "HELP LANGUAGES")) {
            static const char languages_help[] =
                "Programs are compiled inside Open400i from stream files (WRKSTMF lists\n"
                "them, EDTSTMF name edits one) into NAME.PGM, which CALL NAME runs:\n"
                "  CRTBNDC PGM(name) SRCSTMF(file.c)          C, with occ\n"
                "  CRTBNDCBL PGM(name) SRCSTMF(file.cob)      COBOL: cobc, then occ\n"
                "  CRTBNDRPG PGM(name) SRCSTMF(file.rpgle)    free-form RPG: rpgc, then occ\n"
                "  CRTSQLCBL PGM(name) SRCSTMF(file.cob)      COBOL with EXEC SQL\n"
                "  CRTSQLRPG PGM(name) SRCSTMF(file.rpgle)    RPG with exec sql\n"
                "  CALL name [PARM(a 'b c')]                  up to 4 parameters\n"
                "COBOL INDEXED, RELATIVE and SEQUENTIAL files and RPG file operations\n"
                "(CHAIN, READE, SETLL, ...) use record files: make them with CRTPF and\n"
                "CRTLF, look at them with DSPPFM. Embedded SQL sets SQLCODE, SQLSTATE,\n"
                "SQLERRMC and SQLROWS after each statement (HELP SQL for the statements).\n"
                "A disk made by `make run-languages` holds the compilers and examples;\n"
                "DSPSTMF try.txt there lists commands to try. Main menu option 10 has\n"
                "these commands too.\n";
            console_write_bytes(languages_help, sizeof(languages_help) - 1U);
            continue;
        }
        if (command_equals(command, "SIGNOFF") || command_equals(command, "0")) {
            sql_session_end(console_job_id);
            audit_record(AUDIT_EVENT_SIGNOFF, user_id, 0, 0U);
            if (session_current != 0) console_write_text("Session ended.\n");
            else console_write_bytes("Boot halted by selection\n", 25);
            return 0;
        }
        const char *arguments = command_argument(command, "CRTOBJ");
        if (arguments != 0) {
            command_create_object(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "CRTLIB");
        if (arguments != 0) {
            command_create_library(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "WRKLIB");
        if (arguments != 0 && *arguments == '\0') {
            command_work_libraries(user_id, objects, sizeof(objects));
            continue;
        }
        arguments = command_argument(command, "DSPOBJ");
        if (arguments != 0) {
            command_display_object(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "WRKDTAQ");
        if (arguments != 0) {
            command_work_data_queues(user_id, arguments, objects, sizeof(objects));
            continue;
        }
        arguments = command_argument(command, "WRKFILE");
        if (arguments != 0) {
            command_work_files(user_id, arguments, objects, sizeof(objects));
            continue;
        }
        if (command_equals(command, "WRKSTMF")) {
            command_work_stream_files(user_id);
            continue;
        }
        if (command_equals(command, "WRKSPLF")) {
            command_work_spooled_files(user_id);
            continue;
        }
        if ((arguments = command_argument(command, "DSPSPLF")) != 0) {
            command_display_spooled_file(user_id, arguments);
            continue;
        }
        if ((arguments = command_argument(command, "DLTSPLF")) != 0) {
            command_delete_spooled_file(user_id, arguments);
            continue;
        }
        if ((arguments = command_argument(command, "CPYSPLF")) != 0) {
            command_copy_spooled_file(user_id, arguments);
            continue;
        }
        if ((arguments = command_argument(command, "PRTSPLF")) != 0) {
            command_print_spooled_file(user_id, arguments);
            continue;
        }
        if (command_equals(command, "STRPRTWTR")) {
            if (!printer_present()) {
                console_failure(OPEN400I_MSG_NOTFOUND,
                                "No printer: start QEMU with one (make run does; see HELP PRTSPLF).\n");
            } else {
                printer_writer_on = 1;
                command_completed = 1;
                console_write_text("Printer writer started: new spooled files print by themselves.\n");
            }
            continue;
        }
        if (command_equals(command, "ENDPRTWTR")) {
            printer_writer_on = 0;
            command_completed = 1;
            console_write_text("Printer writer ended; PRTSPLF n still prints one.\n");
            continue;
        }
        if ((arguments = command_argument(command, "DSPSTMF")) != 0) {
            command_display_stream_file(user_id, arguments);
            continue;
        }
        if ((arguments = command_argument(command, "DLTSTMF")) != 0) {
            command_delete_stream_file(user_id, arguments);
            continue;
        }
        if ((arguments = command_argument(command, "EDTSTMF")) != 0) {
            command_edit_stream_file(user_id, arguments);
            continue;
        }
        if ((arguments = command_argument(command, "CRTSQLRPG")) != 0 ||
            (arguments = command_argument(command, "CRTSQLCBL")) != 0) {
            int rpg = command_argument(command, "CRTSQLRPG") != 0;
            int selection = command_create_sql_program(arguments, user_id, programs,
                                                       program_count, rpg);
            if (selection > 0) return selection;
            continue;
        }
        if ((arguments = command_argument(command, "CRTBNDRPG")) != 0) {
            int selection = command_create_rpg_program(arguments, user_id, programs,
                                                       program_count);
            if (selection > 0) return selection;
            continue;
        }
        if ((arguments = command_argument(command, "CRTBNDCBL")) != 0) {
            int selection = command_create_cobol_program(arguments, user_id, programs,
                                                         program_count);
            if (selection > 0) return selection;
            continue;
        }
        if ((arguments = command_argument(command, "CRTBNDC")) != 0) {
            int selection = command_create_c_program(arguments, programs, program_count);
            if (selection > 0) return selection;
            continue;
        }
        arguments = command_argument(command, "ADDLINE");
        if (arguments != 0) {
            command_add_line(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "WRKOBJ");
        if (arguments != 0) {
            command_work_objects(user_id, arguments, objects, sizeof(objects));
            continue;
        }
        arguments = command_argument(command, "DSPJOB");
        if (arguments != 0) {
            uint32_t requested_job_id = 0;
            if (*arguments != '\0' &&
                !parse_job_id(arguments, &requested_job_id)) {
                console_failure(OPEN400I_MSG_INPUT, "Usage: DSPJOB [job-id]\n");
                continue;
            }
            if (!job_queue_report_pending(user_id, requested_job_id))
                job_log_display(user_id, requested_job_id);
            continue;
        }
        if (command_equals(command, "WRKJOBH")) {
            job_log_history(user_id);
            continue;
        }
        arguments = command_argument(command, "SNDMSG");
        if (arguments != 0) {
            if (!command_send_message(user_id, arguments))
                console_failure(OPEN400I_MSG_INPUT, "Usage: SNDMSG TOUSR(profile|*ALL) text\n");
            continue;
        }
        arguments = command_argument(command, "SNDBRKMSG");
        if (arguments != 0) {
            (void)command_send_break_message(user_id, arguments);
            continue;
        }
        if (command_equals(command, "DSPMSG")) {
            command_display_messages(user_id);
            continue;
        }
        if (command_equals(command, "WRKINQ")) {
            command_work_inquiries(user_id);
            continue;
        }
        arguments = command_argument(command, "RPYINQ");
        if (arguments != 0) {
            command_reply_inquiry(user_id, arguments);
            continue;
        }
        if (command_equals(command, "CLRMSGQ")) {
            command_clear_messages(user_id);
            continue;
        }
        if (command_equals(command, "DSPAUDLOG")) {
            command_display_audit_log(user_id, 0);
            continue;
        }
        arguments = command_argument(command, "DSPAUDLOG");
        if (arguments != 0) {
            command_display_audit_log(user_id, arguments);
            continue;
        }
        if (command_equals(command, "DSPSYSSTS")) {
            command_display_system_status();
            continue;
        }
        if (command_equals(command, "NETSTAT")) {
            command_netstat();
            continue;
        }
        arguments = command_argument(command, "PING");
        if (arguments != 0) {
            command_ping(arguments);
            continue;
        }
#ifdef OPEN400I_TEST_HOOKS
        /* Test kernels only (make check-exceptions): fault in the kernel. */
        if (command_equals(command, "TESTKEXC TRAP")) {
            console_write_text("Kernel trap follows.\n");
            __asm__ volatile("tw 31,0,0" ::: "memory");
            continue;
        }
        if (command_equals(command, "TESTKEXC ILLEGAL")) {
            console_write_text("Kernel illegal instruction follows.\n");
            __asm__ volatile(".long 0" ::: "memory");
            continue;
        }
#endif
        if (command_equals(command, "WRKRPYLE")) {
            command_display_reply_list();
            continue;
        }
        arguments = command_argument(command, "ADDRPYLE");
        if (arguments != 0) {
            command_add_reply_entry(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "RMVRPYLE");
        if (arguments != 0) {
            command_remove_reply_entry(user_id, arguments);
            continue;
        }
        if (command_equals(command, "DSPMSGD")) {
            console_write_text(
                "Message IDs for command failures (MONMSG MSGID):\n"
                "  ID       SEV  MEANING\n"
                "  OPN0000       any failure (in MONMSG lists only)\n"
                "  OPN0001  30   command failed (no closer class)\n"
                "  OPN0002  30   object, library, file, queue, profile or program not found\n"
                "  OPN0003  30   a called program or script failed\n"
                "  OPN0005  50   storage error\n"
                "  OPN0013  40   not authorized\n"
                "  OPN0016  20   record locked by another job\n"
                "  OPN0017  20   already exists\n"
                "  OPN0022  30   command input not valid\n"
                "  OPN0028  40   file, queue, table or list is full\n"
                "  OPN0039  30   library is not empty\n"
                "  OPN0061  20   no such record, entry, key or list member\n"
                "  OPN0074  40   damaged, or not that kind of object\n"
                "  OPN0090  30   value too long for its target\n"
                "DSPMSGD MSGF(*SYSTEM) shows their message texts (RTVMSG MSGID(OPNnnnn)).\n");
            continue;
        }
        if (command_equals(command, "DSPTIME")) {
            clock_write_now("Date and time: ");
            continue;
        }
        if (command_equals(command, "SUPPORT")) {
            console_write_text(
                "Support Open400i\n"
                "  Open400i is free and is written in spare time. If it helps you\n"
                "  learn, you can support this project and donate here:\n"
                "    " OPEN400I_DONATE_URL "\n"
                "  Thank you!\n");
            /* The link as a QR code, to open it with a phone. */
            if (qr_show(OPEN400I_DONATE_URL, sizeof(OPEN400I_DONATE_URL) - 1U, "Donate to Open400i"))
                menu_pause = 0;
            continue;
        }
        arguments = command_argument(command, "QRCODE");
        if (arguments != 0) {
            uint32_t length = 0;
            while (arguments[length] != '\0') ++length;
            while (length > 0 && arguments[length - 1U] == ' ') --length;
            if (length == 0) {
                console_write_text("QRCODE text: shows the text (up to 134 bytes) as a QR code.\n");
            } else {
                char caption[29];
                uint32_t shown = length < 28U ? length : 28U;
                for (uint32_t i = 0; i < shown; ++i) caption[i] = arguments[i];
                caption[shown] = '\0';
                if (qr_show(arguments, length, caption)) menu_pause = 0;
            }
            continue;
        }
        if (command_equals(command, "ABOUT")) {
            console_write_text(
                "About Open400i, version " OPEN400I_VERSION "\n"
                "  An independent operating system for learning, written for the\n"
                "  64-bit PowerPC pseries machine of QEMU and inspired by midrange\n"
                "  business systems. It is not IBM i, contains no IBM code and claims\n"
                "  no compatibility; its screens, messages and commands are its own.\n"
                "  Inside: object storage with libraries, user profiles and authority,\n"
                "  record files and an SQL subset, jobs, job logs and messages, a 5250\n"
                "  terminal service, and C, COBOL and RPG compilers that run here.\n"
                "  Source: " OPEN400I_SOURCE_URL " (MIT License)\n"
                "\n"
                "Author\n"
                "  Mihai-Nicolae Popescu, an engineer in Bucharest, Romania, working as\n"
                "  a mainframe system programmer, with experience in RISC-V CPU design\n"
                "  verification, mainframe DevOps system engineering, technical support\n"
                "  and telecom service engineering, and doctoral research at the\n"
                "  Politehnica University of Bucharest.\n"
                "  Profile: https://www.linkedin.com/in/popescumihai92/\n");
            continue;
        }
        if (command_equals(command, "DSPPWDRULE")) {
            command_display_password_rules();
            continue;
        }
        arguments = command_argument(command, "CHGPWDRULE");
        if (arguments != 0) {
            command_change_password_rules(user_id, arguments);
            continue;
        }
        if (command_equals(command, "DSPTIMLMT")) {
            console_write_text("Program time limit: ");
            console_write_u32(open400i_user_time_limit_seconds);
            console_write_text(" s.\n");
            continue;
        }
        arguments = command_argument(command, "CHGTIMLMT");
        if (arguments != 0) {
            /* System-wide, saved in SYSTEM/SETTINGS for later boots. */
            if (!command_require_admin(user_id)) continue;
            while (*arguments == ' ') ++arguments;
            uint32_t seconds = 0;
            int valid = *arguments != '\0';
            for (const char *p = arguments; *p != '\0'; ++p) {
                if (*p < '0' || *p > '9' || seconds > OPEN400I_TIME_LIMIT_MAX) {
                    valid = 0;
                    break;
                }
                seconds = seconds * 10U + (uint32_t)(*p - '0');
            }
            if (!valid || seconds == 0 || seconds > OPEN400I_TIME_LIMIT_MAX) {
                console_write_text("Use CHGTIMLMT seconds (1-3600).\n");
                continue;
            }
            uint32_t previous = open400i_user_time_limit_seconds;
            open400i_user_time_limit_seconds = seconds;
            if (settings_save() != 0) {
                open400i_user_time_limit_seconds = previous;
                console_write_text("System settings could not be saved; limit unchanged.\n");
                continue;
            }
            console_write_text("Program time limit changed to ");
            console_write_u32(seconds);
            console_write_text(" s.\n");
            audit_record(AUDIT_EVENT_CHGTIMLMT, user_id, 0, seconds);
            continue;
        }
        arguments = command_argument(command, "HLDJOB");
        if (arguments != 0) {
            command_job_control(user_id, arguments, 0);
            continue;
        }
        arguments = command_argument(command, "RLSJOB");
        if (arguments != 0) {
            command_job_control(user_id, arguments, 1);
            continue;
        }
        arguments = command_argument(command, "ENDJOB");
        if (arguments != 0) {
            command_job_control(user_id, arguments, 2);
            continue;
        }
        if (command_equals(command, "WRKJOBQ")) {
            job_queue_display(user_id);
            continue;
        }
        if (command_equals(command, "RUNJOB")) {
            int selection = job_queue_select(user_id, programs, program_count);
            if (selection >= 0) return selection;
            continue;
        }
        arguments = command_argument(command, "RUNJOB");
        const char *run_rest = arguments != 0 ? command_argument(arguments, "*ALL") : 0;
        if (run_rest != 0 && *run_rest != '\0') {
            char raw[4];
            int32_t maxact = 0;
            const char *rest = run_rest;
            if (script_keyword_value(rest, "MAXACT", raw, sizeof(raw)) <= 0 ||
                !script_parse_integer(raw, &maxact) || maxact < 1 || maxact > 4) {
                console_failure(OPEN400I_MSG_INPUT, "Usage: RUNJOB *ALL [MAXACT(1-4)]\n");
                continue;
            }
            if (jobs_run_concurrent(user_id, (uint32_t)maxact, programs,
                                    program_count) == 0) return 0;
            continue;
        }
        if (command_equals(command, "RUNJOB *ALL")) {
            run_all_remaining = job_queue_ready_count(user_id);
            if (run_all_remaining == 0) {
                /* Let RUNJOB explain: empty queue, all held, or bad data. */
                (void)job_queue_select(user_id, programs, program_count);
            }
            continue;
        }
        if (command_equals(command, "CHGPWD")) {
            command_change_password(user_id);
            continue;
        }
        if (command_equals(command, "WRKUSRPRF")) {
            command_work_profiles();
            continue;
        }
        arguments = command_argument(command, "DSPUSRPRF");
        if (arguments != 0) {
            command_display_profile(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "CRTUSRPRF");
        if (arguments != 0) {
            command_create_profile(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "CHGUSRPRF");
        if (arguments != 0) {
            command_change_profile(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "DLTOBJ");
        if (arguments != 0) {
            command_delete_object(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "DLTLIB");
        if (arguments != 0) {
            command_delete_library(user_id, arguments, objects, sizeof(objects));
            continue;
        }
        arguments = command_argument(command, "CHGOBJOWN");
        if (arguments != 0) {
            command_change_object_owner(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "GRTOBJAUT");
        if (arguments != 0) {
            command_object_authority(user_id, arguments, 1);
            continue;
        }
        int file_command = record_file_command(command, &arguments);
        if (file_command >= 0) {
            command_record_file(user_id, arguments, file_command);
            continue;
        }
        arguments = command_argument(command, "RVKOBJAUT");
        if (arguments != 0) {
            command_object_authority(user_id, arguments, 0);
            continue;
        }
        arguments = command_argument(command, "DSPOBJAUT");
        if (arguments != 0) {
            command_display_object_authority(user_id, arguments);
            continue;
        }
        arguments = command_argument(command, "DLTUSRPRF");
        if (arguments != 0) {
            command_delete_profile(user_id, arguments, objects, sizeof(objects));
            continue;
        }
        arguments = command_argument(command, "SBMJOB SCRIPT");
        if (arguments != 0) {
            command_submit_script(user_id, arguments);
            continue;
        }
        if (command_equals(command, "SBMJOB")) {
            static const char usage[] = "Use SBMJOB followed by a catalog name or number.\n";
            console_write_bytes(usage, sizeof(usage) - 1U);
            continue;
        }
        if (command[0] >= '0' && command[0] <= '0' + program_count &&
            command[1] == '\0') {
            if (command[0] == '0') {
                console_write_bytes("Boot halted by selection\n", 25);
                return 0;
            }
            console_write_bytes("Boot choice: ", 13);
            console_write_bytes(command, 1);
            console_write_bytes("\n", 1);
            return (int)(command[0] - '0');
        }
        int is_submit = 0;
        uint32_t submit_limit = 0;
        char submit_name[32];
        const char *argument = command_argument(command, "SBMJOB");
        if (argument != 0) {
            is_submit = 1;
            if (!submit_split_limit(user_id, argument, submit_name,
                                    sizeof(submit_name), &submit_limit))
                continue;
            argument = submit_name;
        } else {
            argument = command_argument(command, "CALL");
            /* CALL program PARM(...): split off the parameters for the run. */
            if (argument != 0 && *argument != '\0') {
                static char call_name[OPEN400I_PROGRAM_NAME_BYTES];
                if (!call_prepare(argument, call_name, 0)) continue;
                argument = call_name;
            }
        }
        if (argument != 0 && *argument != '\0') {
            if (*argument >= '1' && *argument <= '0' + program_count &&
                argument[1] == '\0') {
                uint32_t index = (uint32_t)(*argument - '1');
                if (!is_submit) return (int)index + 1;
                (void)command_submit_program(user_id, programs[index].name,
                                             submit_limit);
                continue;
            }
            int submitted = 0;
            for (uint32_t i = 0; i < program_count; ++i) {
                if (command_equals(argument, programs[i].name)) {
                    if (is_submit) {
                        (void)command_submit_program(user_id,
                                                     programs[i].name,
                                                     submit_limit);
                        submitted = 1;
                        break;
                    }
                    static const char calling[] = "Calling program: ";
                    console_write_bytes(calling, sizeof(calling) - 1U);
                    uint32_t name_length = 0;
                    while (name_length < OPEN400I_PROGRAM_NAME_BYTES &&
                           programs[i].name[name_length] != '\0') ++name_length;
                    console_write_bytes(programs[i].name, name_length);
                    console_write_bytes("\n", 1);
                    return (int)i + 1;
                }
            }
            if (submitted) continue;
            /* Not in the catalog: a program compiled into NAME.PGM. */
            char file[STREAM_FILE_NAME_BYTES];
            uint32_t file_length = stream_program_file(argument, file);
            if (!is_submit && file_length != 0 &&
                stream_file_size(user_id, file, file_length) > 0) {
                uint32_t n = 0;
                while (argument[n] != '\0' && n + 1U < OPEN400I_PROGRAM_NAME_BYTES) {
                    stream_program_call_name[n] = file[n];
                    ++n;
                }
                stream_program_call_name[n] = '\0';
                console_write_text("Calling program: ");
                console_write_text(stream_program_call_name);
                console_write_text(" (stream file ");
                console_write_text(file);
                console_write_text(")\n");
                return STREAM_PROGRAM_SELECTION;
            }
        }
        static const char unknown[] = "Unknown command or program. Enter HELP.\n";
        user_program_clear_parameters(); /* from a CALL whose program was not found */
        console_write_bytes(unknown, sizeof(unknown) - 1U);
    }
}

static void console_write_u32(uint32_t value)
{
    char digits[10];
    uint32_t length = 0;
    do {
        digits[length++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0 && length < sizeof(digits));
    while (length != 0) console_write_bytes(&digits[--length], 1);
}

static void console_write_hex32(uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    for (int shift = 28; shift >= 0; shift -= 4)
        console_write_bytes(&digits[(value >> shift) & 0xFU], 1);
}

/*
 * QEMU's pSeries virtual terminal is exposed through the sPAPR hypervisor
 * call interface. 0x58 is H_PUT_TERM_CHAR; it writes a short byte string to
 * the VTY whose unit address is OPEN400I_VTY_REG.
 *
 * The unit address is an hcall identifier, not a memory-mapped UART register.
 */
/*
 * Kernel boot marker.
 *
 * This variable is stored in the BSS section.
 *
 * The boot assembly code must initialize BSS to zero before
 * entering kernel_main().
 *
 * We use this variable to verify that the kernel reached
 * its C initialization stage.
 *
 * The volatile keyword prevents the compiler from optimizing
 * away accesses to this variable.
 */

volatile uint64_t open400i_boot_marker;

/* Recorded for early-boot inspection and used by the device-tree parser. */
volatile uint64_t open400i_fdt_address;
volatile uint64_t open400i_initial_gprs[10];
volatile uint64_t open400i_memory_base;
volatile uint64_t open400i_memory_size;
volatile uint64_t open400i_hpt_group_mask;
volatile uint64_t open400i_timer_ticks;
uintptr_t open400i_relocation_delta;

extern void open400i_timer_vector_handler(void);

/* Install the Book3S decrementer vector and arm a periodic timer. The vector
 * contains a relative branch, so it remains valid at the runtime ELF address. */
static int timer_start(void)
{
    const uintptr_t vector_address = 0x900;
    uintptr_t handler = (uintptr_t)open400i_timer_vector_handler;
    int64_t displacement = (int64_t)handler - (int64_t)vector_address;

    if ((displacement & 3) != 0 || displacement < -0x02000000LL ||
        displacement > 0x01FFFFFCLL) {
        return 0;
    }

    /* PowerPC's I-form branch: opcode 18, signed 26-bit relative offset. */
    uint32_t branch = 0x48000000U |
                      ((uint32_t)displacement & 0x03FFFFFCU);
    __asm__ volatile("stw %0,0(%1)"
                     :: "r"(branch), "b"(vector_address) : "memory");

    __asm__ volatile("sync\n\t"
                     "dcbst 0,%0\n\t"
                     "sync\n\t"
                     "icbi 0,%0\n\t"
                     "isync"
                     :: "r"(vector_address) : "memory");

    uintptr_t ticks_address = (uintptr_t)&open400i_timer_ticks;
    __asm__ volatile("mtspr 274,%0" :: "r"(ticks_address) : "memory");

    /* Clear DEC with a 10,000,000 timebase-tick interval before enabling EE. */
    __asm__ volatile("lis 0,0x0098\n\t"
                     "ori 0,0,0x9680\n\t"
                     "mtspr 22,0\n\t"
                     "mfmsr 0\n\t"
                     "ori 0,0,0x8000\n\t"
                     "mtmsrd 0\n\t"
                     "isync"
                     ::: "r0", "memory");
    return 1;
}

/* Stop the demonstration timer after its three-tick smoke check. */
static void timer_stop(void)
{
    /* Clear only numeric MSR bit 15 (EE), preserving PR and all other state. */
    __asm__ volatile("mfmsr 0\n\t"
                     "li 9,1\n\t"
                     "sldi 9,9,15\n\t"
                     "andc 0,0,9\n\t"
                     "mtmsrd 0\n\t"
                     "isync"
                     ::: "r0", "r9", "memory");
}

/* A temporary identity-mapped bump allocator for the first kernel milestone. */
extern char __kernel_end[];
static uintptr_t next_free_page;
static uintptr_t free_page_head;
static uintptr_t heap_cursor;
static uintptr_t heap_page_end;

#define PAGE_SIZE 4096ULL
#define GUEST_RAM_END ((uintptr_t)OPEN400I_RAM_MIB * 1024ULL * 1024ULL)
#define FDT_MAGIC 0xD00DFEEDU
#define FDT_HEADER_BYTES 40U
#define FDT_SCAN_BYTES (32U * 1024U * 1024U)

static uint32_t fdt_word(const volatile uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) |
           ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) |
           (uint32_t)bytes[3];
}

static int fdt_header_valid(uintptr_t address)
{
    if (address < 0x00100000 || address > GUEST_RAM_END - FDT_HEADER_BYTES)
        return 0;

    const volatile uint8_t *header = (const volatile uint8_t *)address;
    uint32_t total_size = fdt_word(header + 4);
    uint32_t structure_offset = fdt_word(header + 8);
    uint32_t strings_offset = fdt_word(header + 12);
    uint32_t version = fdt_word(header + 20);
    uint32_t strings_size = fdt_word(header + 32);
    uint32_t structure_size = fdt_word(header + 36);

    return fdt_word(header) == FDT_MAGIC &&
           total_size >= FDT_HEADER_BYTES && total_size <= FDT_SCAN_BYTES &&
           address + total_size <= GUEST_RAM_END &&
           structure_offset <= total_size && structure_size >= 8 &&
           structure_size <= total_size - structure_offset &&
           strings_offset <= total_size &&
           strings_size <= total_size - strings_offset &&
           version >= 16 && version <= 17 &&
           fdt_word(header + structure_offset) == 1 &&
           fdt_word(header + structure_offset + structure_size - 4) == 9;
}

/* Search the top 32 MiB, reserved by pSeries firmware for boot-time data. */
static uintptr_t find_fdt(void)
{
    uintptr_t start = GUEST_RAM_END - FDT_SCAN_BYTES;
    uintptr_t address = (GUEST_RAM_END - FDT_HEADER_BYTES) & ~(uintptr_t)3;

    while (address >= start) {
        if (fdt_word((const volatile uint8_t *)address) == FDT_MAGIC &&
            fdt_header_valid(address)) return address;

        address -= 4;
    }

    return 0;
}

static int bytes_equal(const volatile uint8_t *left, const char *right,
                       uint32_t length)
{
    for (uint32_t i = 0; i < length; ++i) {
        if (left[i] != (uint8_t)right[i]) {
            return 0;
        }
    }
    return 1;
}

static uint64_t fdt_cells_to_u64(const volatile uint8_t *value,
                                uint32_t cell_count)
{
    uint64_t result = 0;
    for (uint32_t i = 0; i < cell_count; ++i) {
        result = (result << 32) | fdt_word(value + i * 4);
    }
    return result;
}

/* Read the hypervisor-owned HPT size advertised on the pSeries CPU node. */
/*
 * Returns 32-bit cell `cell` of property `property` (name_length bytes, no
 * NUL) in the first CPU node (rtas_node 0) or in the root-level /rtas node
 * (rtas_node 1), or 0 if it is missing or the FDT is malformed.
 */
static uint32_t parse_fdt_node_cell(uintptr_t fdt_address, int rtas_node,
                                    const char *property,
                                    uint32_t name_length, uint32_t cell)
{
    const volatile uint8_t *fdt = (const volatile uint8_t *)fdt_address;
    uint32_t structure_size = fdt_word(fdt + 36);
    uint32_t strings_size = fdt_word(fdt + 32);
    const volatile uint8_t *structure = fdt + fdt_word(fdt + 8);
    const volatile uint8_t *strings = fdt + fdt_word(fdt + 12);
    uint32_t cursor = 0;
    uint32_t depth = 0;
    uint32_t cpu_depth = UINT32_MAX;

    while (cursor + 4 <= structure_size) {
        uint32_t token = fdt_word(structure + cursor);
        cursor += 4;
        if (token == 1) { /* FDT_BEGIN_NODE */
            uint32_t start = cursor;
            while (cursor < structure_size && structure[cursor] != 0) ++cursor;
            if (cursor >= structure_size) return 0;
            uint32_t length = cursor - start;
            if (rtas_node
                    ? depth == 1U && length == 4 &&
                      bytes_equal(structure + start, "rtas", 4)
                    : (length >= 5 && bytes_equal(structure + start, "cpu@", 4)) ||
                      (length >= 15 && bytes_equal(structure + start,
                                                    "PowerPC,POWER", 12)))
                cpu_depth = depth + 1U;
            cursor = (cursor + 4U) & ~3U;
            ++depth;
        } else if (token == 2) { /* FDT_END_NODE */
            if (depth == cpu_depth) cpu_depth = UINT32_MAX;
            if (depth != 0) --depth;
        } else if (token == 3) { /* FDT_PROP */
            if (cursor + 8 > structure_size) return 0;
            uint32_t length = fdt_word(structure + cursor);
            uint32_t name_offset = fdt_word(structure + cursor + 4);
            cursor += 8;
            if (length > structure_size - cursor || name_offset >= strings_size)
                return 0;
            const volatile uint8_t *name = strings + name_offset;
            if (depth == cpu_depth && length >= (cell + 1U) * 4U &&
                name_offset + name_length < strings_size &&
                bytes_equal(name, property, name_length) && name[name_length] == 0)
                return fdt_word(structure + cursor + cell * 4U);
            cursor = (cursor + length + 3U) & ~3U;
        } else if (token == 4) { /* FDT_NOP */
            continue;
        } else if (token == 9) { /* FDT_END */
            break;
        } else {
            return 0;
        }
    }
    return 0;
}

/*
 * Set when /chosen/bootargs (QEMU -append) contains the word
 * open400.recover=secadm: the console operator asks to recover the
 * security administrator after every administrator password was lost.
 */
static int boot_recover_admin;

static void parse_fdt_bootargs(uintptr_t fdt_address)
{
    static const char wanted[] = "open400.recover=secadm";
    const uint32_t wanted_length = sizeof(wanted) - 1U;
    const volatile uint8_t *fdt = (const volatile uint8_t *)fdt_address;
    uint32_t structure_size = fdt_word(fdt + 36);
    uint32_t strings_size = fdt_word(fdt + 32);
    const volatile uint8_t *structure = fdt + fdt_word(fdt + 8);
    const volatile uint8_t *strings = fdt + fdt_word(fdt + 12);
    uint32_t cursor = 0, depth = 0, chosen_depth = UINT32_MAX;
    while (cursor + 4 <= structure_size) {
        uint32_t token = fdt_word(structure + cursor);
        cursor += 4;
        if (token == 1) {
            uint32_t start = cursor;
            while (cursor < structure_size && structure[cursor] != 0) ++cursor;
            if (cursor >= structure_size) return;
            if (depth == 1U && cursor - start == 6U &&
                bytes_equal(structure + start, "chosen", 6))
                chosen_depth = depth + 1U;
            cursor = (cursor + 4U) & ~3U;
            ++depth;
        } else if (token == 2) {
            if (depth == chosen_depth) chosen_depth = UINT32_MAX;
            if (depth != 0) --depth;
        } else if (token == 3) {
            if (cursor + 8 > structure_size) return;
            uint32_t length = fdt_word(structure + cursor);
            uint32_t name_offset = fdt_word(structure + cursor + 4);
            cursor += 8;
            if (length > structure_size - cursor || name_offset >= strings_size) return;
            const volatile uint8_t *name = strings + name_offset;
            if (depth == chosen_depth && name_offset + 8U < strings_size &&
                bytes_equal(name, "bootargs", 8) && name[8] == 0) {
                const volatile uint8_t *text = structure + cursor;
                /* Whole words only: preceded and followed by a blank or the end. */
                for (uint32_t i = 0; i + wanted_length <= length; ++i) {
                    if ((i == 0 || text[i - 1U] == ' ') &&
                        bytes_equal(text + i, wanted, wanted_length) &&
                        (i + wanted_length == length || text[i + wanted_length] == ' ' ||
                         text[i + wanted_length] == 0))
                        boot_recover_admin = 1;
                }
            }
            cursor = (cursor + length + 3U) & ~3U;
        } else if (token == 4) {
            continue;
        } else {
            return;
        }
    }
}

static uint32_t parse_fdt_cpu_cell(uintptr_t fdt_address, const char *property,
                                   uint32_t name_length, uint32_t cell)
{
    return parse_fdt_node_cell(fdt_address, 0, property, name_length, cell);
}

static uint32_t parse_fdt_pft_shift(uintptr_t fdt_address)
{
    uint32_t shift = parse_fdt_cpu_cell(fdt_address, "ibm,pft-size", 12, 1);
    return shift >= 18 && shift <= 31 ? shift : 0;
}

static void parse_fdt_timebase(uintptr_t fdt_address)
{
    uint32_t hz = parse_fdt_cpu_cell(fdt_address, "timebase-frequency", 18, 0);
    if (hz >= 1000000U) open400i_timebase_hz = hz;
    clock_rtas_token = parse_fdt_node_cell(fdt_address, 1, "get-time-of-day",
                                           15, 0);
    parse_fdt_bootargs(fdt_address);
}

/* Find the first memory range described by the FDT's /memory node. */
static int parse_fdt_memory(uintptr_t fdt_address)
{
    const volatile uint8_t *fdt = (const volatile uint8_t *)fdt_address;
    uint32_t total_size = fdt_word(fdt + 4);
    uint32_t structure_offset = fdt_word(fdt + 8);
    uint32_t strings_offset = fdt_word(fdt + 12);
    uint32_t strings_size = fdt_word(fdt + 32);
    uint32_t structure_size = fdt_word(fdt + 36);
    const volatile uint8_t *structure = fdt + structure_offset;
    const volatile uint8_t *strings = fdt + strings_offset;
    uint32_t address_cells = 2;
    uint32_t size_cells = 2;

    if (fdt_word(fdt) != FDT_MAGIC || total_size < FDT_HEADER_BYTES ||
        structure_offset > total_size || structure_size > total_size - structure_offset ||
        strings_offset > total_size || strings_size > total_size - strings_offset ||
        fdt_word(structure) != 1) {
        return 0;
    }

    /* Read the root cell widths. The root node name is an empty string. */
    uint32_t cursor = 4;
    while (cursor < structure_size && structure[cursor] != 0) ++cursor;
    if (cursor >= structure_size) return 0;
    cursor = (cursor + 4) & ~3U;
    while (cursor + 12 <= structure_size) {
        uint32_t token = fdt_word(structure + cursor);
        if (token == 4) { cursor += 4; continue; }
        if (token != 3) break;
        uint32_t length = fdt_word(structure + cursor + 4);
        uint32_t name_offset = fdt_word(structure + cursor + 8);
        if (name_offset >= strings_size || length > structure_size - cursor - 12)
            return 0;
        const volatile uint8_t *prop = strings + name_offset;
        const volatile uint8_t *value = structure + cursor + 12;
        if (length == 4 && bytes_equal(prop, "#address-cells", 14))
            address_cells = fdt_word(value);
        else if (length == 4 && bytes_equal(prop, "#size-cells", 11))
            size_cells = fdt_word(value);
        cursor = (cursor + 12 + length + 3) & ~3U;
    }

    /* Locate the pSeries memory node name in the structure block directly.
     * The node is root-level in this platform's FDT; direct search avoids
     * walking the large, deeply nested PCI subtree ahead of it. */
    for (uint32_t name_start = 4; name_start + 8 <= structure_size; ++name_start) {
        if (!bytes_equal(structure + name_start, "memory@", 7)) continue;
        uint32_t name_end = name_start;
        while (name_end < structure_size && structure[name_end] != 0) ++name_end;
        if (name_end >= structure_size) continue;

        uint32_t name_length = name_end - name_start;
        if (name_length <= 7) continue;

        cursor = (name_end + 4) & ~3U;
        while (cursor + 4 <= structure_size) {
            uint32_t token = fdt_word(structure + cursor);
            cursor += 4;
            if (token == 2) break;
            if (token == 4) continue;
            if (token != 3 || cursor + 8 > structure_size) return 0;

            uint32_t length = fdt_word(structure + cursor);
            uint32_t name_offset = fdt_word(structure + cursor + 4);
            cursor += 8;
            if (length > structure_size - cursor || name_offset >= strings_size)
                return 0;
            const volatile uint8_t *prop = strings + name_offset;
            const volatile uint8_t *value = structure + cursor;
            if (name_offset + 3 < strings_size &&
                bytes_equal(prop, "reg", 3) && prop[3] == 0 &&
                address_cells >= 1 && address_cells <= 2 &&
                size_cells >= 1 && size_cells <= 2 &&
                length >= 4 * (address_cells + size_cells)) {
                uint64_t memory_base = fdt_cells_to_u64(value, address_cells);
                uint64_t memory_size = fdt_cells_to_u64(
                    value + address_cells * 4, size_cells);
                if (memory_size == 0 || memory_base >= GUEST_RAM_END ||
                    memory_size > GUEST_RAM_END - memory_base ||
                    memory_base + memory_size <= (uintptr_t)__kernel_end)
                    return 0;

                open400i_memory_base = memory_base;
                open400i_memory_size = memory_size;
                parse_fdt_timebase(fdt_address);
                uint32_t hpt_shift = parse_fdt_pft_shift(fdt_address);
                if (hpt_shift == 0) {
                    uint32_t memory_shift = 0;
                    uint64_t rounded = 1;
                    while (rounded < memory_size && memory_shift < 63) {
                        rounded <<= 1;
                        ++memory_shift;
                    }
                    hpt_shift = memory_shift > 6 ? memory_shift - 6 : 18;
                    if (hpt_shift < 18) hpt_shift = 18;
                }
                open400i_hpt_group_mask =
                    (1ULL << (hpt_shift - 7U)) - 1U;
                return 1;
            }
            cursor = (cursor + length + 3) & ~3U;
        }
        return 0;
    }
    return 0;
}

void *page_alloc(void)
{
    if (next_free_page == 0) {
        uintptr_t kernel_end = (uintptr_t)__kernel_end;
        next_free_page = (kernel_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    }

    uintptr_t ram_end = open400i_memory_size != 0
        ? (uintptr_t)(open400i_memory_base + open400i_memory_size)
        : GUEST_RAM_END;

    /* Reuse returned pages before extending the bump region. */
    if (free_page_head != 0) {
        uintptr_t page = free_page_head;
        free_page_head = *(uintptr_t *)page;
        return (void *)page;
    }

    if (ram_end < PAGE_SIZE || next_free_page > ram_end - PAGE_SIZE) {
        return 0;
    }

    /*
     * User programs are loaded at their own physical addresses in
     * 0x10000000-0x14000000 (segments, heap and stack; 2026-12-06), so
     * kernel pages never come from there.
     */
    if (next_free_page >= 0x10000000ULL &&
        next_free_page < 0x10000000ULL + MMU_SPACES * 0x04000000ULL) {
        next_free_page = 0x10000000ULL + MMU_SPACES * 0x04000000ULL; /* spaces, 2026-12-14 */
        if (next_free_page > ram_end - PAGE_SIZE) return 0;
    }
    /* Nor from the program staging area (2026-12-07). */
    if (next_free_page >= OPEN400I_PROGRAM_STAGING &&
        next_free_page < OPEN400I_PROGRAM_STAGING + OPEN400I_PROGRAM_MAX) {
        next_free_page = OPEN400I_PROGRAM_STAGING + OPEN400I_PROGRAM_MAX;
        if (next_free_page > ram_end - PAGE_SIZE) return 0;
    }
    void *page = (void *)next_free_page;
    next_free_page += PAGE_SIZE;
    return page;
}

/* Return a page to a LIFO free list. Reject unaligned, out-of-range, and
 * duplicate frees so allocator bookkeeping errors fail closed. */
int page_free(void *memory)
{
    uintptr_t page = (uintptr_t)memory;
    uintptr_t ram_end = open400i_memory_size != 0
        ? (uintptr_t)(open400i_memory_base + open400i_memory_size)
        : GUEST_RAM_END;
    uintptr_t first_page = ((uintptr_t)__kernel_end + PAGE_SIZE - 1) &
                           ~(PAGE_SIZE - 1);

    if (memory == 0 || ram_end < PAGE_SIZE ||
        (page & (PAGE_SIZE - 1)) != 0 ||
        page < first_page || page >= next_free_page ||
        page > ram_end - PAGE_SIZE) {
        return 0;
    }

    for (uintptr_t current = free_page_head; current != 0;
         current = *(uintptr_t *)current) {
        if (current == page) return 0;
    }

    *(uintptr_t *)page = free_page_head;
    free_page_head = page;
    return 1;
}

/* Small page-backed kernel heap for early boot allocations. Requests are
 * 16-byte aligned, cannot exceed one page, and are not yet individually freed. */
static void *kmalloc(uint64_t bytes)
{
    if (bytes == 0 || bytes > PAGE_SIZE) return 0;
    bytes = (bytes + 15U) & ~15ULL;

    if (heap_cursor == 0 || bytes > heap_page_end - heap_cursor) {
        void *page = page_alloc();
        if (page == 0) return 0;
        heap_cursor = (uintptr_t)page;
        heap_page_end = heap_cursor + PAGE_SIZE;
    }

    void *result = (void *)heap_cursor;
    heap_cursor += bytes;
    return result;
}


/*
 * ============================================================================
 * kernel_main()
 * ============================================================================
 *
 * This is the main entry point of the Open400i kernel.
 *
 * It is called by boot/entry.S.
 *
 * At this early development stage, we do not yet have:
 *
 * - Serial console
 * - Memory manager
 * - Interrupt controller
 * - Device manager
 * - Scheduler
 *
 * Those components will be introduced incrementally.
 *
 * ============================================================================
 */

void kernel_main(uint64_t arg0, uint64_t arg1, uintptr_t relocation_delta)
{
    (void)arg1;
    open400i_relocation_delta = relocation_delta;

    /* Establish deterministic allocator state even if firmware left RAM dirty. */
    next_free_page = 0;
    free_page_head = 0;
    heap_cursor = 0;
    heap_page_end = 0;
    open400i_memory_base = 0;
    open400i_memory_size = 0;


    /*
     * Store a recognizable 64-bit value.
     *
     * Hexadecimal representation:
     *
     * 0x4F 50 45 4E 34 30 30 49
     *
     * These bytes correspond to the ASCII characters:
     *
     * OPEN400I
     */
    open400i_boot_marker = 0x4F50454E34303049ULL;

    /* Make early boot observable before adding drivers and a shell. */
    /* These constants are packed in display order for the PAPR hcall ABI. */
    console_write_word(0x4F70656E34303069ULL, 8); /* "Open400i" */
    console_write_word(0x20302E382E362062ULL, 8); /* " 0.8.6 b" (VERSION) */
    console_write_word(0x6F6F746564206F6EULL, 8); /* "ooted on" */
    console_write_word(0x2051454D55207073ULL, 8); /* " QEMU ps" */
    console_write_word(0x65726965730D0A00ULL, 7); /* "eries\r\n" */

    /* On a conventional pSeries Linux handoff arg0 is the FDT pointer. */
    open400i_fdt_address = arg0;
    if (!fdt_header_valid((uintptr_t)arg0)) {
        open400i_fdt_address = find_fdt();
    }

    if (open400i_fdt_address != 0) {
        console_write_word(0x46445420666F756EULL, 8); /* "FDT foun" */
        console_write_word(0x640D0A0000000000ULL, 3); /* "d\r\n" */
        if (parse_fdt_memory(open400i_fdt_address)) {
            console_write_word(0x52414D206D617020ULL, 8); /* "RAM map " */
            console_write_word(0x666F756E640D0A00ULL, 7); /* "found\r\n" */
            console_write_text("Timebase: ");
            console_write_u32((uint32_t)open400i_timebase_hz);
            console_write_text(" Hz\n");
            clock_write_now("Clock: ");
        } else {
            /* Keep the configured QEMU RAM limit as a safe early fallback. */
            console_write_word(0x52414D206D617020ULL, 8); /* "RAM map " */
            console_write_word(0x696E76616C69640DULL, 8); /* "invalid\r" */
            console_write_word(0x0A00000000000000ULL, 1); /* "\n" */
        }
    } else {
        console_write_word(0x4E6F204644540D0AULL, 8); /* "No FDT\r\n" */
    }

    /* Check distinct page allocation and read/write, then verify that freeing
     * a page makes it available again through the free list. */
    volatile uint64_t *page_a = (volatile uint64_t *)page_alloc();
    volatile uint64_t *page_b = (volatile uint64_t *)page_alloc();
    volatile uint64_t *page_c = 0;
    if (page_a != 0 && page_b != 0 && page_a != page_b) {
        page_a[0] = 0x4F50454E34303031ULL;
        page_b[0] = 0x4F50454E34303032ULL;
        if (page_a[0] == 0x4F50454E34303031ULL &&
            page_b[0] == 0x4F50454E34303032ULL) {
            console_write_word(0x5061676520616C6CULL, 8); /* "Page all" */
            console_write_word(0x6F6361746F72204FULL, 8); /* "ocator O" */
            console_write_word(0x4B0D0A0000000000ULL, 3); /* "K\r\n" */
        } else {
            console_write_word(0x5061676520746573ULL, 8); /* "Page tes" */
            console_write_word(0x74206661696C0D0AULL, 8); /* "t fail\r\n" */
        }
        if (page_free((void *)page_a)) {
            page_c = (volatile uint64_t *)page_alloc();
            if (page_c == page_a) {
                console_write_word(0x46726565206C6973ULL, 8); /* "Free lis" */
                console_write_word(0x74204F4B0D0A0000ULL, 6); /* "t OK\r\n" */
            } else {
                console_write_word(0x5265757365206661ULL, 8); /* "Reuse fa" */
                console_write_word(0x696C65640D0A0000ULL, 6); /* "iled\r\n" */
            }
        } else {
            console_write_word(0x4672656520666169ULL, 8); /* "Free fai" */
            console_write_word(0x6C65640D0A0000ULL, 5); /* "led\r\n" */
        }
    } else {
        console_write_word(0x5061676520616C6CULL, 8); /* "Page all" */
        console_write_word(0x6F63206661696C0DULL, 8); /* "oc fail\r" */
        console_write_word(0x0A00000000000000ULL, 1);
    }

    /* Exercise the page-backed kernel heap and its alignment guarantee. */
    volatile uint64_t *heap_a = (volatile uint64_t *)kmalloc(24);
    volatile uint64_t *heap_b = (volatile uint64_t *)kmalloc(64);
    if (heap_a != 0 && heap_b != 0 && heap_a != heap_b &&
        (((uintptr_t)heap_a & 15U) == 0) && (((uintptr_t)heap_b & 15U) == 0)) {
        heap_a[0] = 0x4F50454E48454150ULL;
        heap_b[0] = 0x4F50454E48454151ULL;
        if (heap_a[0] == 0x4F50454E48454150ULL &&
            heap_b[0] == 0x4F50454E48454151ULL) {
            console_write_word(0x4B65726E656C2068ULL, 8); /* "Kernel h" */
            console_write_word(0x656170204F4B0D0AULL, 8); /* "eap OK\r\n" */
        }
    }

    /* Confirm that real decrementer exceptions arrive and rearm periodically. */
    if (timer_start()) {
        /*
         * Bounded wait (about 0.5 s at QEMU's 512 MHz timebase) so a missing
         * interrupt is reported instead of hanging the boot. Three ticks at
         * the 10,000,000-tick interval take about 60 ms. (Until 2026-12-05
         * the handler's "addi 0,0,1" stored 1 on every tick, because RA=0
         * means literal zero; see boot/entry.S.)
         */
        uint64_t wait_start = console_timebase();
        while (open400i_timer_ticks < 3 &&
               console_timebase() - wait_start < 256ULL * 1024ULL * 1024ULL) {
            __asm__ volatile("or 27,27,27" ::: "memory");
        }
        timer_stop();
        if (open400i_timer_ticks < 3) {
            console_write_text("Timer interrupt not observed (");
            console_write_u32((uint32_t)open400i_timer_ticks);
            console_write_text(" of 3 ticks)\n");
        } else {
            console_write_word(0x54696D657220696EULL, 8); /* "Timer in" */
            console_write_word(0x7465727275707420ULL, 8); /* "terrupt " */
            console_write_word(0x4F4B0D0A00000000ULL, 4); /* "OK\r\n" */
        }
    } else {
        console_write_word(0x54696D6572207365ULL, 8); /* "Timer se" */
        console_write_word(0x747570206661696CULL, 8); /* "tup fail" */
        console_write_word(0x0D0A000000000000ULL, 2);
    }

    /* From here on every exception reaches the kernel's own handlers, also
     * before the first program runs (2026-12-06). */
    if (!open400i_exception_context_install())
        console_write_text("Exception vectors not installed\n");

    struct open400i_program_entry programs[OPEN400I_MAX_PROGRAMS];
    uint32_t program_count = 0;
    uint64_t program_size = 0;
    uint8_t *program_image = (uint8_t *)OPEN400I_PROGRAM_STAGING;
    int net_status = net_init(open400i_fdt_address);
    if (net_status == 1)
        console_write_text("Network: virtual LAN up, address 10.0.2.15\n");
    else if (net_status < 0)
        console_write_text("Network: virtual LAN setup failed\n");
    {
        /* Device interrupts end the idle wait (2026-12-11, see user.c). */
        uint32_t irqs[2];
        uint64_t units[2] = {0, 0};
        irqs[0] = net_fdt_vio_irq(open400i_fdt_address, "vty@", &units[0]);
        irqs[1] = net_status == 1 ? net_fdt_vio_irq(open400i_fdt_address, "l-lan@", &units[1]) : 0U;
        device_interrupts = open400i_interrupts_start(
            parse_fdt_node_cell(open400i_fdt_address, 1, "ibm,set-xive", 12, 0),
            parse_fdt_node_cell(open400i_fdt_address, 1, "ibm,int-on", 10, 0),
            irqs, units, 2);
    }
    int storage_status = vscsi_block_smoke(open400i_fdt_address,
                                            programs,
                                            OPEN400I_MAX_PROGRAMS,
                                            &program_count);
    if (storage_status == 1) {
        console_write_word(0x735041505220626CULL, 8); /* "sPAPR bl" */
        console_write_word(0x6F636B20492F4F20ULL, 8); /* "ock I/O " */
        console_write_word(0x4F4B0D0A00000000ULL, 4); /* "OK\r\n" */
        console_write_bytes("Program catalog loaded\n", 23);
        int object_status = object_store_init();
        if (object_status >= 0) {
            console_write_bytes("Object store mounted\n", 21);
            if (object_status > 0)
                console_write_bytes("Incomplete object tail ignored\n", 31);
            int stream_status = stream_file_init();
            if (stream_status > 0)
                console_write_text("Stream files mounted\n");
            else if (stream_status == 0)
                console_write_text("Stream files: new area ready\n");
            else
                console_write_text("Stream files: none (the disk is smaller than 64 MiB)\n");
            int profile_status = profile_store_init();
            if (profile_status < 0) {
                console_write_bytes("Profile store mount failed\n", 27);
                storage_status = 0;
            } else if (profile_status == 2) {
                console_write_text("Profiles migrated; SECADM administrator added\n");
            } else if (profile_status == 3) {
                console_write_text("Profile table upgraded to format 4 (password history)\n");
            } else if (profile_status > 0) {
                console_write_bytes("Profiles created\n", 17);
            } else {
                console_write_bytes("Profiles loaded\n", 16);
            }
            if (storage_status == 1) settings_load();
            if (storage_status == 1 && boot_recover_admin) {
                int recovered = profile_store_recover_admin();
                if (recovered < 0) {
                    console_write_text("Recovery failed: SECADM could not be restored.\n");
                } else {
                    console_write_text("Recovery: SECADM is enabled with no password; "
                                       "the next sign-on sets it.\n"
                                       "Remove open400.recover=secadm before the next boot.\n");
                    audit_record(AUDIT_EVENT_RECOVERY, 0U, "SECADM", (uint32_t)recovered);
                }
            }
        } else {
            console_write_bytes("Object store mount failed\n", 26);
            storage_status = 0;
        }
    } else {
        console_write_word(0x7350415052206469ULL, 8); /* "sPAPR di" */
        console_write_word(0x736B207265616420ULL, 8); /* "sk read " */
        console_write_word(0x6661696C0D0A0000ULL, 6); /* "fail\r\n" */
        console_write_word(0x3078000000000000ULL, 2); /* "0x" */
        for (int shift = 16; shift >= 0; shift -= 4) {
            uint8_t digit = (uint8_t)((storage_status >> shift) & 0xFU);
            console_write_word((uint64_t)(digit < 10 ? '0' + digit : 'A' + digit - 10) << 56, 1);
        }
        console_write_word(0x0D0A000000000000ULL, 2);
    }

    uint32_t active_user_id = 0;
    if (storage_status == 1) {
        session_wait_ok = 1;
        const struct open400i_user_profile *selected_profile =
            boot_menu_select_profile();
        session_wait_ok = 0;
        if (selected_profile == 0 || user_program_set_identity(
                selected_profile->user_id, selected_profile->group_id) != 0) {
            console_write_bytes("Profile activation failed\n", 26);
            vscsi_close();
            storage_status = 0;
        } else {
            active_user_id = selected_profile->user_id;
            break_seen = break_generation - 1U; /* break messages sent while signed off */
            console_identity_user = selected_profile->user_id;
            console_identity_group = selected_profile->group_id;
            uint32_t unread = msgq_unread(active_user_id);
            if (unread != 0) {
                console_write_text("You have ");
                console_write_u32(unread);
                console_write_text(" new message(s). Use DSPMSG.\n");
            }
        }
    }

    if (storage_status == 1) {
        session_programs = programs;
        session_program_count = program_count;
        for (;;) {
            int selection = boot_menu_select_program(programs, program_count,
                                                      active_user_id);
            if (selection == 0) {
                vscsi_close();
                console_write_bytes("Boot halted by selection\n", 25);
                net_remote_close();
                net_close();
                break;
            }
            if (selection < 0) continue;

            const char *job_program_name = 0;
            if (selection == STREAM_PROGRAM_SELECTION) {
                /* A compiled program: the stream file NAME.PGM. */
                char file[STREAM_FILE_NAME_BYTES];
                uint32_t file_length = stream_program_file(stream_program_call_name, file);
                int read = file_length == 0 ? -22 :
                    stream_file_read(active_user_id, file, file_length, 0,
                                     program_image, (uint32_t)OPEN400I_PROGRAM_MAX);
                int size = file_length == 0 ? -22 :
                    stream_file_size(active_user_id, file, file_length);
                if (read <= 0 || read != size) {
                    console_failure(OPEN400I_MSG_STORAGE,
                                    "Program stream file not loaded (larger than 32 MiB or unreadable).\n");
                    user_program_clear_parameters();
                    continue;
                }
                program_size = (uint64_t)read;
                job_program_name = stream_program_call_name;
            } else {
                int load_status = vscsi_load_program((uint32_t)selection - 1U,
                                                     program_image,
                                                     OPEN400I_PROGRAM_MAX,
                                                     &program_size);
                if (load_status != 0) {
                    console_write_bytes("Selected ELF load failed\n", 25);
                    vscsi_close();
                    break;
                }
                job_program_name = programs[selection - 1].name;
            }

            uint32_t current_job_number = selected_job_is_queued
                ? selected_queued_job_id : 0;
            if (!selected_job_is_queued &&
                job_queue_allocate_id(active_user_id,
                                      &current_job_number) != 0) {
                console_write_bytes("Could not assign a job ID; program not run.\n",
                                    44);
                continue;
            }

            console_write_bytes("Selected ELF loaded\n", 20);
            uint64_t program_start = console_timebase();
            int run_status = user_program_run(program_image, program_size);
            console_write_elapsed(program_start);
            int log_saved = job_log_save(active_user_id, current_job_number,
                                         job_program_name, run_status) == 0;
            if (!log_saved)
                console_write_bytes("Job log save failed\n", 20);
            else
                console_write_bytes("Job log saved\n", 14);
            if (selected_job_is_queued && log_saved &&
                open400i_user_cleanup_ok) {
                job_queue_remove_completed(active_user_id, selected_queued_job_id);
                job_notify_completion(active_user_id, selected_queued_job_id,
                    programs[selection - 1].name, open400i_user_exit_valid,
                    open400i_user_exit_valid
                        ? (uint32_t)open400i_user_exit_status
                        : (uint32_t)run_status);
            }
            console_write_bytes("Job ", 4);
            console_write_u32(current_job_number);
            console_write_bytes(" exit status: 0x", 16);
            console_write_hex32((uint32_t)open400i_user_exit_status);
            console_write_bytes("\n", 1);
            {
                const char *result_text = 0;
                int result_length = user_program_result(&result_text);
                if (result_length >= 0) {
                    console_write_text("Program result: ");
                    console_write_bytes(result_text, (uint32_t)result_length);
                    console_write_bytes("\n", 1);
                }
            }
            if (open400i_user_exit_valid)
                console_write_bytes("User program exit OK\n", 21);
            else {
                static const char error_prefix[] = "User program failed, code 0x";
                console_write_bytes(error_prefix, sizeof(error_prefix) - 1U);
                console_write_hex32((uint32_t)run_status);
                console_write_bytes("\n", 1);
            }
            console_write_bytes("Job complete: ", 14);
            console_write_u32(current_job_number);
            console_write_bytes("\n", 1);
            if (!open400i_user_cleanup_ok) {
                console_write_bytes("Job cleanup failed; stopping\n", 29);
                vscsi_close();
                break;
            }
        }
    }


    /*
     * Kernel halt loop.
     *
     * We intentionally stop execution here.
     *
     * A real operating system must not return from its kernel
     * entry point to the bootloader.
     *
     * Later, this loop will be replaced with the kernel's
     * main initialization sequence and scheduler.
     */

    for (;;)
    {
        /*
         * Prevent the compiler from removing the loop body.
         *
         * This instruction does not perform useful work.
         * It simply acts as a harmless PowerPC instruction.
         */
        __asm__ volatile ("or 27,27,27" ::: "memory");
    }
}
