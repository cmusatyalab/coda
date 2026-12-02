/* BLURB gpl

                           Coda File System
                              Release 8

          Copyright (c) 1987-2026 Carnegie Mellon University
                  Additional copyrights listed below

This  code  is  distributed "AS IS" without warranty of any kind under
the terms of the GNU General Public Licence Version 2, as shown in the
file  LICENSE.  The  technical and financial  contributors to Coda are
listed in the file CREDITS.

                        Additional copyrights

#*/

#include <stdlib.h>
#include <stdio.h>
#include <sys/time.h>
#include <assert.h>
#include <signal.h>

#include <lwp/lwp.h>
#include <lwp/timedelta.h>

static void OtherProcess(void *arg)
{
    PROCESS parent = (PROCESS)arg;
    for (;;) {
        /* we just yield */
#if 0
	LWP_DispatchProcess();
#else
        LWP_QSignal(parent);
        LWP_QWait();
#endif
    }
}

int main(int argc, char **argv)
{
    struct timeval elapsed;
    PROCESS pid, otherpid;
    long i, count, usec;
    static char c[] = "OtherProcess";

    count = argc > 1 ? atoi(argv[1]) : 10000;

    cont_sw_threshold.tv_sec  = 0;
    cont_sw_threshold.tv_usec = 10000;

    assert(LWP_Init(LWP_VERSION, 0, &pid) == LWP_SUCCESS);
    assert(LWP_CreateProcess(OtherProcess, 16384, 0, (char *)pid, c,
                             &otherpid) == LWP_SUCCESS);
    assert(IOMGR_Initialize() == LWP_SUCCESS);

    FT_Interval_Start(&elapsed);

    for (i = 0; i < count; i++) {
#if 0
        LWP_DispatchProcess();
#else
        LWP_QSignal(otherpid);
        LWP_QWait();
#endif
    }

    usec = FT_Interval_End(&elapsed);

    if (count) {
        printf("%ld milliseconds for %ld Yields (%f usec per Yield)\n",
               usec / 1000, count, (float)(usec / count));
    }

    LWP_TerminateProcessSupport();
    exit(EXIT_SUCCESS);
}
