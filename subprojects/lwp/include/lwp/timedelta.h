/* BLURB lgpl

			    Coda File System
				Release 8

	      Copyright (c) 2026 Carnegie Mellon University
		    Additional copyrights listed below

This  code  is  distributed "AS IS" without warranty of any kind under
the  terms of the  GNU  Library General Public Licence  Version 2,  as
shown in the file LICENSE. The technical and financial contributors to
Coda are listed in the file CREDITS.

			Additional copyrights
#*/

#ifndef _LWP_TIMEDELTA_H_
#define _LWP_TIMEDELTA_H_

#ifdef __cplusplus
extern "C" {
#endif

/* fasttime.c routines to measure elapsed time intervals */

#include <sys/time.h>
#include <stdint.h>

/* Mark the start time. */
void FT_Interval_Start(struct timeval *tv);

/* Mark the end time and calculate elapsed time.
 *
 * 'tv' will be updated in place for elapsed time, this function also returns
 * the same interval in microseconds. */
int64_t FT_Interval_End(struct timeval *tv);

#ifdef __cplusplus
}
#endif

#endif /* _LWP_TIMEDELTA_H_ */
