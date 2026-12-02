# Fast Time package

The Fast Time package allows the caller to find out the current time of day
without incurring the expense of a kernel call.  It works by mapping the page
of the kernel that has the kernels time-of-day variable and examining it
directly.  Currently, this package only works on Suns.  You may call the
routines on other machines, but they will run more slowly.

The time-of-day routines are declared in `<lwp/lwp.h>`.  The elapsed-time
routines are declared in `<lwp/timedelta.h>`.

The initialization routine for this package is fairly expensive since it does a
lookup of a kernel symbol via `nlist()`.  If you have a program which runs for
only a short time, you may wish to call `FT_Init` with the `notReally`
parameter true to prevent the lookup from taking place.  This is useful if you
are using another package that uses Fast Time (such as RPC2).

## Fast Time Primitives

### FT\_Init

``` c
int FT_Init(
    in int printErrors,
    in int notReally
);
```

Initialize the Fast Time package.  This call mmaps the kernel page with the
time of day variable.  If the routine returns -1, calls to `FT_GetTimeOfDay`
will still work properly, but will make a kernel call.

**Parameters**

:   `printErrors`

    :   Print error messages on stderr if something goes wrong.

:   `notReally`

    :   Don't really do the memory mapping.  Make `FT_GetTimeOfDay` make a
        kernel call.

**Completion Codes**

:   `0`

    :   No problems.

:   `-1`

    :   Error in initialization.

### FT\_GetTimeOfDay

``` c
int FT_GetTimeOfDay(
    out struct timeval *tv,
    out struct timezone *tz
);
```

This function has the same calling sequence as the kernel's `gettimeofday`
routine.  If the `tz` parameter is not zero, or if initialization failed, or if
the `notReally` parameter in the initialization was true, then this routine
calls `gettimeofday`.  Otherwise, it looks at the mapped kernel pages.

**Parameters**

:   `tv`

    :   Where to put the time of day.

:   `tz`

    :   Where to put the time zone information.

**Completion Codes**

:   `0`

    :   No problem.

:   `-1`

    :   Something went wrong.

### FT\_Interval\_Start

``` c
void FT_Interval_Start(
    out struct timeval *tv
);
```

Record the starting point of an elapsed-time measurement.  When a monotonic
clock is available, `CLOCK_MONOTONIC` is used; otherwise the routine falls back
to `gettimeofday`.  The value stored in `tv` is an opaque timestamp and should
not be interpreted directly; pass it to `FT_Interval_End` when the operation
completes.

**Parameters**

:   `tv`

    :   Where to store the starting timestamp.

### FT\_Interval\_End

``` c
int64_t FT_Interval_End(
    in out struct timeval *tv
);
```

Record the end of an elapsed-time measurement and replace the timestamp in
`tv` with the elapsed interval.  The same interval is returned in microseconds.
The value of `tv` must have been initialized by `FT_Interval_Start`.

When `FT_Interval_Start` used a monotonic clock, the result is not affected by
changes to the system time of day.

**Parameters**

:   `tv`

    :   The starting timestamp from `FT_Interval_Start`; updated in place with
        the elapsed interval.

**Return Value**

:   The elapsed time in microseconds.

**Example**

``` c
#include <lwp/timedelta.h>

struct timeval elapsed;
int64_t usec;

FT_Interval_Start(&elapsed);
do_work();
usec = FT_Interval_End(&elapsed);
```
