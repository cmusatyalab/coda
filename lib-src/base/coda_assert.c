/* BLURB lgpl

			Coda File System
			    Release 8

	Copyright (c) 1987-2026 Carnegie Mellon University
		Additional copyrights listed below

This  code  is  distributed "AS IS" without warranty of any kind under
the  terms of the  GNU  Library General Public Licence  Version 2,  as
shown in the file LICENSE. The technical and financial contributors to
Coda are listed in the file CREDITS.

		    Additional copyrights
			none currently

#*/

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#ifdef HAVE_EXECINFO_H
#include <execinfo.h>
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#ifdef HAVE_UNWIND_BACKTRACE
#include <unwind.h>
#endif
#include "coda_assert.h"

void (*coda_assert_cleanup)() = (void (*)())0;
int coda_assert_action        = CODA_ASSERT_SLEEP;

#ifdef HAVE_BACKTRACE
#if defined(HAVE_UNWIND_BACKTRACE) && (defined(__GNUC__) || defined(__clang__))
/* LWP allocates a separate stack for each user-level thread and enters it
 * through a signal handler.  An unbounded unwind walks off that stack, across
 * the signal frame, and into the scheduler's stack.  Stop at the edge of the
 * current LWP stack so the backtrace remains useful (and safe).  The weak
 * references keep libbase usable in programs that do not link liblwp. */
extern void *LWP_ThisProcess(void) __attribute__((weak));
extern int LWP_StackUsed(void *pid, int *max, int *used) __attribute__((weak));

struct coda_bt_state {
    void **buf;
    int max;
    int n;
    uintptr_t low;
    uintptr_t high;
};

static _Unwind_Reason_Code coda_bt_cb(struct _Unwind_Context *ctx, void *arg)
{
    struct coda_bt_state *st = arg;
    uintptr_t cfa            = (uintptr_t)_Unwind_GetCFA(ctx);
    uintptr_t ip             = (uintptr_t)_Unwind_GetIP(ctx);

    if (st->n > 0 && st->low && (cfa < st->low || cfa >= st->high))
        return _URC_END_OF_STACK;

    if (ip && st->n < st->max)
        st->buf[st->n++] = (void *)ip;

    return _URC_NO_REASON;
}

static int coda_backtrace(void **buf, int max)
{
    struct coda_bt_state st = { buf, max, 0, 0, 0 };

    if (LWP_ThisProcess && LWP_StackUsed) {
        void *pid     = LWP_ThisProcess();
        int stacksize = 0, used = 0;

        if (pid) {
            LWP_StackUsed(pid, &stacksize, &used);
            if (stacksize > 0) {
                uintptr_t sp = (uintptr_t)&st;

                /* The current SP is inside the LWP stack; anything more than
                 * one stack size away is the scheduler's stack on the other
                 * side of the signal frame. */
                st.low  = (sp > (uintptr_t)stacksize) ? sp - stacksize : 1;
                st.high = sp + stacksize;
            }
        }
    }

    if (st.low && st.high) {
        _Unwind_Backtrace(coda_bt_cb, &st);
        return st.n;
    }

    return backtrace(buf, max);
}
#else
#define coda_backtrace backtrace
#endif
#endif /* HAVE_BACKTRACE */

void coda_assert(const char *pred, const char *file, int line)
{
    fprintf(stderr, "Assertion failed: %s, file \"%s\", line %d\n", pred, file,
            line);
    fflush(stderr);

#ifdef HAVE_BACKTRACE
#define BT_BUF_SIZE 64
    void *bt_buf[BT_BUF_SIZE];
    int nptrs;

    fprintf(stderr, "***BackTrace***\n");
    fflush(stderr);

    nptrs = coda_backtrace(bt_buf, BT_BUF_SIZE);
    backtrace_symbols_fd(bt_buf, nptrs, STDERR_FILENO);
#endif

    if (coda_assert_cleanup)
        (coda_assert_cleanup)();

    switch (coda_assert_action) {
    default:
        fprintf(
            stderr,
            "coda_assert: bad coda_assert_action value %d, assuming CODA_ASSERT_SLEEP\n",
            coda_assert_action);
        fflush(stderr);

    case CODA_ASSERT_SLEEP:
        fprintf(stderr,
                "Sleeping forever.  You may use gdb to attach to process %d.",
                (int)getpid());
        fflush(stderr);
        for (;;)
            sleep(1);
        break;

    case CODA_ASSERT_EXIT:
        fprintf(stderr, "EXITING! Bye!\n");
        fflush(stderr);
        exit(150);
        break;

    case CODA_ASSERT_ABORT:
        fprintf(stderr, "TRYING TO DUMP CORE\n");
        fflush(stderr);
        abort();
        break;
    }
}

void coda_note(const char *pred, const char *file, int line)
{
    fprintf(stderr, "Note failed: %s, file \"%s\", line %d\n", pred, file,
            line);
    fflush(stderr);
}
