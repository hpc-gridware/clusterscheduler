/*___INFO__MARK_BEGIN_NEW__*/
/*************************************************************************
 *
 *  Copyright 2003 Sun Microsystems, Inc.
 *  Copyright 2023-2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief Unit tests for calendar in `daemons/qmaster`
 */

#include <cstdio>
#include <ctime>

#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_calendar.h"
#include "sgeobj/sge_qinstance_state.h"
#include "sgeobj/tom/ocs_tom_CAL.h"
#include "tom/ocs_Element.h"

#include "sge_c_gdi.h"
#include "sge_calendar_qmaster.h"
#include "msg_common.h"
#include "sgeobj/sge_answer.h"

#include "ocs_test_model.h"

/** @brief One calendar definition to parse and check */
typedef struct {
   const char *year_cal;    ///< year calendar definition
   const char *week_cal;    ///< week calendar definition
   const char *description; ///< human-readable description for test output
} cal_entry_t;

/** @brief One moment to check a calendar against
 *
 * A calendar answers two questions at once - what state the queue is in now,
 * and when it next changes - so a case carries both, twice over for the
 * calendars that change state twice.
 */
typedef struct {
   int       cal_nr;   ///< index into calendars[]
   struct tm now;      ///< simulated current date/time
   struct tm result1;  ///< expected time of first state change
   int       state1;   ///< expected current state
   struct tm result2;  ///< expected time of second state change
   int       state2;   ///< expected second state (-1 = no second entry)
} date_entry_t;

/** @brief One time frame to check a calendar against
 *
 * A calendar says what state the queue should be in at a given moment, so a
 * test case is a calendar, a moment, and the state expected then.
 */
typedef struct {
   int       cal_nr;     ///< index into calendars[]
   struct tm start_time; ///< start of the time frame under test
   uint32_t  duration;   ///< duration of the time frame in seconds
   bool      open;       ///< expected result: calendar open during this frame
} time_frame_entry_t;

static cal_entry_t calendars[] = {
/* year calendar */  {"1.2.2004-1.3.2004=suspended", "NONE",
                      "queue is suspended in March 2004"},

                     {"1.2.2004-1.3.2004=off", "NONE",
                      "queue is off in March 2004"},

                     {"1.2.2004-1.4.2004=off 1.3.2004-1.5.2004=off", "NONE",
                      "queue is off from March till June 2004, using 2 calendar entries"},

                     {"1.2.2004-1.4.2004=suspended 1.3.2004-1.5.2004=off", "NONE",
                      "two overlapping calendar entries, one off, one suspended"},

                     {"1.2.2004-1.4.2004=9:0-18:0=suspended", "NONE",
                      "queue is suspended in March 2004 during the day"},

                     {"1.2.2004-1.4.2004=18:0-9:0=suspended", "NONE",
                      "queue is enabled in March 2004 during the day"},

                     {"1.2.2004-1.6.2004=18:0-9:0=suspended 1.3.2004-1.5.2004=suspended", "NONE",
                      "queue is supended during the night, and turned suspended for 2 month."},

/* no calendar */    {"NONE", "NONE",
                      "no calendar defined"},

/* week calendar */  {"NONE", "Mon-Sun=suspended",
                      "queue is always disabled"},

                     {"NONE", "Mon-Sun=09:00-18:00=suspended",
                      "queue is disabled during the day"},

                     {"NONE", "Mon-sun=18:00-09:00=suspended",
                      "queue is disabled during the night"},

                     {"NONE", "Mon,Wed,Fri=09:00-18:00=suspended",
                      "queue is disabled on Monday, Friday, and Wednesday during the day"},

                     {"NONE", "Mon-Wed=09:00-18:00=suspended Mon-Fri=suspended",
                      "queue is disabled on Monday till Wednesday during the day"},

/* mixed calendars */{"1.2.2004-1.3.2004=suspended", "Mon-Sun=09:00-18:00=suspended",
                      "queue is disabled during the day, except from 2/1/2004 till 3/1/2004. During that time it disabled for the whole day."},

                     {"24.12.2004-26.12.2004=on", "Mon-Fri=06:00-18:00=off Mon-Fri=09:00-18:00=suspended",
                      "queue is only enabled on the none working hours and Christmas"},

                     {"1.2.2004-1.3.2004=suspended", "Mon-Sun=suspended Mon-Sun=09:00-18:00=suspended",
                      "queue is always disabled"},

                     {"NONE", "Sun-Wed=on Wed-Sat=on",
                      "queue is always enabled"},

                     {"1.1.2004-1.2.2004=suspended 1.2.2004-1.3.2004=suspended 1.3.2004-1.4.2004=suspended 1.4.2004-30.4.2004=suspended 1.5.2004-1.6.2004=suspended", "NONE",
                      "queue is always disabled"},

                     {"NONE", "Mon-Wed=on Wed-Fri,Wed-Sat,Sun=on",
                      "queue is always enabled"},

                     {"1.2.2004-1.3.2004=on", "Mon-Wed=on Wed-Sun=on Mon-Sun=09:00-18:00=on",
                      "queue is always enabled"},

                     {"NONE", "09:00-18:00=suspended",
                      "queue is suspended from 9 to 6 every day"},

                     {"NONE", "Sun-Sat=suspended Wed-Fri=on",
                      "queue is always suspended except Wednesday till Friday"},

/* disabling queues */{"off",       "NONE", "queue is always off"},
                      {"suspended", "NONE", "queue is always suspended"},
                      {"NONE",      "off",  "queue is always off"},
                      {"NONE",      "suspended", "queue is always suspended"},

/* issue 1787 */      {"NONE", "mon=0:0:0-21:0:0", "queue is off every monday from 0 to 21 hours"},

/* CS-2653 */         {"1.3.2004=0:0-0:10=off","NONE",
                       "queue is off in the first ten minutes of 3/1/2004"},

                      {"1.3.2004-2.3.2004=0:0-0:10=off","NONE",
                       "queue is off in the first ten minutes of 3/1/2004 and 3/2/2004"},

/* CS-3131 */         {"1.3.2004,2.3.2004,3.3.2004,4.3.2004,5.3.2004,6.3.2004,7.3.2004=off", "NONE",
                       "queue is off from 3/1/2004 till 3/7/2004, one year day range per day"},

                      {"1.3.2004,2.3.2004,3.3.2004,4.3.2004,5.3.2004,6.3.2004,7.3.2004=9:0-18:0=off", "NONE",
                       "queue is off during the day from 3/1/2004 till 3/7/2004, one year day range per day"},

/* end of definition */{nullptr, nullptr, nullptr}
};

/*
 * If no state change is expected, set result to {0,0,1,1,0,70,0,0,0} (time_t 0).
 * Time/date: sec, min, hour, mday (from 1), mon (from 0), year (since 1900), 0, 0, 0.
 * state2 == -1 means no second state-change entry is expected.
 */
static date_entry_t tests[] = {
   {0,  {0,0,0, 1,0,104, 0,0,0}, {0,0,0, 1,1,104, 0,0,0}, QI_DO_NOTHING,      {0,0,0, 2,2,104, 0,0,0}, QI_DO_CAL_SUSPEND},
   {0,  {0,0,0, 1,1,104, 0,0,0}, {0,0,0, 2,2,104, 0,0,0}, QI_DO_CAL_SUSPEND,  {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING},
   {0,  {0,0,0, 2,2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING,      {0,0,1, 1,0, 70, 0,0,0}, -1},

   {1,  {0,0,0, 1,0,104, 0,0,0}, {0,0,0, 1,1,104, 0,0,0}, QI_DO_NOTHING,      {0,0,0, 2,2,104, 0,0,0}, QI_DO_CAL_DISABLE},
   {1,  {0,0,0, 1,1,104, 0,0,0}, {0,0,0, 2,2,104, 0,0,0}, QI_DO_CAL_DISABLE,  {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING},
   {1,  {0,0,0, 2,2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING,      {0,0,1, 1,0, 70, 0,0,0}, -1},

   {2,  {0,0,0, 1,0,104, 0,0,0}, {0,0,0, 1,1,104, 0,0,0}, QI_DO_NOTHING,      {0,0,0, 2,4,104, 0,0,1}, QI_DO_CAL_DISABLE},
   {2,  {0,0,0, 1,1,104, 0,0,0}, {0,0,0, 2,4,104, 0,0,1}, QI_DO_CAL_DISABLE,  {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING},
   {2,  {0,0,0, 1,2,104, 0,0,0}, {0,0,0, 2,4,104, 0,0,1}, QI_DO_CAL_DISABLE,  {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING},
   {2,  {0,0,0, 1,3,104, 0,0,0}, {0,0,0, 2,4,104, 0,0,1}, QI_DO_CAL_DISABLE,  {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING},
   {2,  {0,0,0, 2,4,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING,      {0,0,1, 1,0, 70, 0,0,0}, -1},

   {3,  {0,0,0, 1,0,104, 0,0,0}, {0,0,0, 1,1,104, 0,0,0}, QI_DO_NOTHING,      {0,0,0, 2,3,104, 0,0,1}, QI_DO_CAL_SUSPEND},
   {3,  {0,0,0, 1,1,104, 0,0,0}, {0,0,0, 2,3,104, 0,0,1}, QI_DO_CAL_SUSPEND,  {0,0,0, 2,4,104, 0,0,1}, QI_DO_CAL_DISABLE},
   {3,  {0,0,0, 1,2,104, 0,0,0}, {0,0,0, 2,3,104, 0,0,1}, QI_DO_CAL_SUSPEND,  {0,0,0, 2,4,104, 0,0,1}, QI_DO_CAL_DISABLE},
   {3,  {0,0,0, 2,3,104, 0,0,0}, {0,0,0, 2,4,104, 0,0,1}, QI_DO_CAL_DISABLE,  {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING},
   {3,  {0,0,0, 2,4,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING,      {0,0,1, 1,0, 70, 0,0,0}, -1},

   {4,  {0,0, 0, 1,0,104, 0,0,0}, {0,0, 9, 1,1,104, 0,0,0}, QI_DO_NOTHING,     {0,0,18, 1,1,104, 0,0,0}, QI_DO_CAL_SUSPEND},
   {4,  {0,0, 0, 2,2,104, 0,0,0}, {0,0, 9, 2,2,104, 0,0,0}, QI_DO_NOTHING,     {0,0,18, 2,2,104, 0,0,0}, QI_DO_CAL_SUSPEND},
   {4,  {0,0,10, 2,2,104, 0,0,0}, {0,0,18, 2,2,104, 0,0,0}, QI_DO_CAL_SUSPEND, {0,0, 9, 3,2,104, 0,0,0}, QI_DO_NOTHING},
   {4,  {0,0,19, 2,2,104, 0,0,0}, {0,0, 9, 3,2,104, 0,0,0}, QI_DO_NOTHING,     {0,0,18, 3,2,104, 0,0,0}, QI_DO_CAL_SUSPEND},
   {4,  {0,0, 0, 2,4,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0},  QI_DO_NOTHING,     {0,0,1, 1,0, 70, 0,0,0}, -1},

   /* CS-2653: the queue is suspended during the night, so the
    * first night of the year range starts at 0:0 on 2/1/2004 and
    * ends at 9:00 on the same day. Until the fix the switch was
    * reported for 18:00 - the state change at the beginning of the
    * day was skipped.
    */
   {5, {0,0, 0, 1,0,104, 0,0,0}, {0,0, 0, 1,1,104, 0,0,0}, QI_DO_NOTHING, {0,0, 9, 1,1,104, 0,0,0}, QI_DO_CAL_SUSPEND},
   {5,  {0,0,20, 1,2,104, 0,0,0}, {0,0, 9, 2,2,104, 0,0,0}, QI_DO_CAL_SUSPEND, {0,0,18, 2,2,104, 0,0,0}, QI_DO_NOTHING},
   {5,  {0,0,10, 2,2,104, 0,0,0}, {0,0,18, 2,2,104, 0,0,0}, QI_DO_NOTHING,     {0,0, 9, 3,2,104, 0,0,0}, QI_DO_CAL_SUSPEND},
   {5,  {0,0, 0, 2,4,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0},  QI_DO_NOTHING,     {0,0,1, 1,0, 70, 0,0,0}, -1},

   {6,  {0,0, 0, 1,2,104, 0,0,0}, {0,0, 9, 2,4,104, 0,0,1}, QI_DO_CAL_SUSPEND, {0,0,18, 2,4,104, 0,0,1}, QI_DO_NOTHING},

   {7,  {0,0, 0, 1,2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0},  QI_DO_NOTHING,     {0,0,1, 1,0, 70, 0,0,0}, -1},

   {8,  {0,0, 0, 1,2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0},  QI_DO_CAL_SUSPEND, {0,0,1, 1,0, 70, 0,0,0}, -1},

   {9,  {0,0, 0, 1,1,104, 0,0,0}, {0,0, 9, 1,1,104, 0,0,0}, QI_DO_NOTHING,     {0,0,18, 1,1,104, 0,0,0}, QI_DO_CAL_SUSPEND},
   {9,  {0,0,10, 1,1,104, 0,0,0}, {0,0,18, 1,1,104, 0,0,0}, QI_DO_CAL_SUSPEND, {0,0, 9, 2,1,104, 0,0,0}, QI_DO_NOTHING},
   {9,  {0,0,20, 1,1,104, 0,0,0}, {0,0, 9, 2,1,104, 0,0,0}, QI_DO_NOTHING,     {0,0,18, 2,1,104, 0,0,0}, QI_DO_CAL_SUSPEND},

   {10, {0,0, 0, 1,1,104, 0,0,0}, {0,0, 9, 1,1,104, 0,0,0}, QI_DO_CAL_SUSPEND, {0,0,18, 1,1,104, 0,0,0}, QI_DO_NOTHING},
   {10, {0,0,20, 1,1,104, 0,0,0}, {0,0, 9, 2,1,104, 0,0,0}, QI_DO_CAL_SUSPEND, {0,0,18, 2,1,104, 0,0,0}, QI_DO_NOTHING},

   {11, {0,0, 0,22,8,104, 0,0,1}, {0,0, 9,22,8,104, 0,0,1}, QI_DO_NOTHING,     {0,0,18,22,8,104, 0,0,1}, QI_DO_CAL_SUSPEND},
   {11, {0,0,10,22,8,104, 0,0,1}, {0,0,18,22,8,104, 0,0,1}, QI_DO_CAL_SUSPEND, {0,0, 9,24,8,104, 0,0,1}, QI_DO_NOTHING},
   {11, {0,0,20,22,8,104, 0,0,1}, {0,0, 9,24,8,104, 0,0,1}, QI_DO_NOTHING,     {0,0,18,24,8,104, 0,0,1}, QI_DO_CAL_SUSPEND},
   {11, {0,0,20,24,8,104, 0,0,1}, {0,0, 9,27,8,104, 0,0,1}, QI_DO_NOTHING,     {0,0,18,27,8,104, 0,0,1}, QI_DO_CAL_SUSPEND},
   {11, {0,0,20,20,8,104, 0,0,1}, {0,0, 9,22,8,104, 0,0,1}, QI_DO_NOTHING,     {0,0,18,22,8,104, 0,0,1}, QI_DO_CAL_SUSPEND},

   {12, {0,0, 0,20,8,104, 0,0,1}, {0,0, 0,25,8,104, 0,0,1}, QI_DO_CAL_SUSPEND, {0,0, 0,27,8,104, 0,0,1}, QI_DO_NOTHING},

   {13, {0,0, 0,20,8,104, 0,0,1}, {0,0, 9,20,8,104, 0,0,1}, QI_DO_NOTHING,     {0,0,18,20,8,104, 0,0,1}, QI_DO_CAL_SUSPEND},
   {13, {0,0, 0, 2,1,104, 0,0,0}, {0,0, 0, 2,2,104, 0,0,0}, QI_DO_CAL_SUSPEND, {0,0, 9, 2,2,104, 0,0,0}, QI_DO_NOTHING},
   {13, {0,0,10, 1,0,104, 0,0,0}, {0,0,18, 1,0,104, 0,0,0}, QI_DO_CAL_SUSPEND, {0,0, 9, 2,0,104, 0,0,0}, QI_DO_NOTHING},

   {14, {0,0, 0,24,11,104, 0,0,0}, {0,0, 6,27,11,104, 0,0,0}, QI_DO_NOTHING,    {0,0, 9,27,11,104, 0,0,0}, QI_DO_CAL_DISABLE},
   {15, {0,0, 0, 1, 2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0},   QI_DO_CAL_SUSPEND, {0,0,1, 1,0, 70, 0,0,0}, -1},
   {16, {0,0, 0, 1, 2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0},   QI_DO_NOTHING,     {0,0,1, 1,0, 70, 0,0,0}, -1},
   {17, {0,0, 0, 2, 0,104, 0,0,0}, {0,0,0, 2, 5,104, 0,0,1},  QI_DO_CAL_SUSPEND, {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING},
   {18, {0,0, 0, 1, 2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0},   QI_DO_NOTHING,     {0,0,1, 1,0, 70, 0,0,0}, -1},
   {19, {0,0, 0, 1, 2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0},   QI_DO_NOTHING,     {0,0,1, 1,0, 70, 0,0,0}, -1},

   {20, {0,0, 0, 1,1,104, 0,0,0}, {0,0, 9, 1,1,104, 0,0,0}, QI_DO_NOTHING,     {0,0,18, 1,1,104, 0,0,0}, QI_DO_CAL_SUSPEND},
   {20, {0,0,10, 1,1,104, 0,0,0}, {0,0,18, 1,1,104, 0,0,0}, QI_DO_CAL_SUSPEND, {0,0, 9, 2,1,104, 0,0,0}, QI_DO_NOTHING},
   {20, {0,0,20, 1,1,104, 0,0,0}, {0,0, 9, 2,1,104, 0,0,0}, QI_DO_NOTHING,     {0,0,18, 2,1,104, 0,0,0}, QI_DO_CAL_SUSPEND},

   {21, {0,0, 0,20,8,104, 0,0,1}, {0,0, 0,22,8,104, 0,0,1}, QI_DO_CAL_SUSPEND, {0,0, 0,25,8,104, 0,0,1}, QI_DO_NOTHING},

   {22, {0,0, 0, 1,2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0}, QI_DO_CAL_DISABLE,  {0,0,1, 1,0, 70, 0,0,0}, -1},
   {23, {0,0, 0, 1,2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0}, QI_DO_CAL_SUSPEND,  {0,0,1, 1,0, 70, 0,0,0}, -1},
   {24, {0,0, 0, 1,2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0}, QI_DO_CAL_DISABLE,  {0,0,1, 1,0, 70, 0,0,0}, -1},
   {25, {0,0, 0, 1,2,104, 0,0,0}, {0,0,1, 1,0, 70, 0,0,0}, QI_DO_CAL_SUSPEND,  {0,0,1, 1,0, 70, 0,0,0}, -1},

   {26, {0,0, 0, 1,2,104, 0,0,0}, {0,0,21, 1,2,104, 0,0,0}, QI_DO_CAL_DISABLE,  {0,0, 0, 8,2,104, 0,0,0}, QI_DO_NOTHING},
   {26, {0,0,10, 1,2,104, 0,0,0}, {0,0,21, 1,2,104, 0,0,0}, QI_DO_CAL_DISABLE,  {0,0, 0, 8,2,104, 0,0,0}, QI_DO_NOTHING},
   {26, {0,0,22, 1,2,104, 0,0,0}, {0,0, 0, 8,2,104, 0,0,0}, QI_DO_NOTHING,      {0,0,21, 8,2,104, 0,0,0}, QI_DO_CAL_DISABLE},
   {26, {0,0,12, 3,2,104, 0,0,0}, {0,0, 0, 8,2,104, 0,0,0}, QI_DO_NOTHING,      {0,0,21, 8,2,104, 0,0,0}, QI_DO_CAL_DISABLE},

   /* CS-2653: a year calendar whose daytime range begins at 0:0 on
    * a day that is still ahead has to arm a state change at 0:0 of
    * that day. Before the fix the next state change was reported as
    * "never" for the single day calendar, and a day too late for the
    * calendar spanning two days.
    */
   {27, {0,0,12, 20,1,104, 0,0,0}, {0,0,0, 1,2,104, 0,0,0}, QI_DO_NOTHING, {0,10,0, 1,2,104, 0,0,0}, QI_DO_CAL_DISABLE},
   {27, {0,58,23, 29,1,104, 0,0,0}, {0,0,0, 1,2,104, 0,0,0}, QI_DO_NOTHING, {0,10,0, 1,2,104, 0,0,0}, QI_DO_CAL_DISABLE},
   {27, {0,5,0, 1,2,104, 0,0,0}, {0,10,0, 1,2,104, 0,0,0}, QI_DO_CAL_DISABLE, {0,0,1, 1,0, 70, 0,0,0}, QI_DO_NOTHING},

   {28, {0,0,12, 20,1,104, 0,0,0}, {0,0,0, 1,2,104, 0,0,0}, QI_DO_NOTHING, {0,10,0, 1,2,104, 0,0,0}, QI_DO_CAL_DISABLE},

   /* CS-3131: a year calendar with one year day range per day for a week. The state computation
    * looks at the next day when a day ends without a state change; the recursion limit of
    * is_year_entry_active() must not cut such a legal calendar short.
    */
   {29, {0,0,12,29,1,104,0,0,0}, {0,0,0,1,2,104,0,0,0}, QI_DO_NOTHING, {0,0,0,8,2,104,0,0,0}, QI_DO_CAL_DISABLE},
   {29, {0,0,0,1,2,104,0,0,0}, {0,0,0,8,2,104,0,0,0}, QI_DO_CAL_DISABLE, {0,0,1,1,0,70,0,0,0}, QI_DO_NOTHING},
   {29, {0,0,12,4,2,104,0,0,0}, {0,0,0,8,2,104,0,0,0}, QI_DO_CAL_DISABLE, {0,0,1,1,0,70,0,0,0}, QI_DO_NOTHING},
   {29, {0,0,0,8,2,104,0,0,0}, {0,0,1,1,0,70,0,0,0}, QI_DO_NOTHING, {0,0,1,1,0,70,0,0,0}, -1},

   {30, {0,0,20,29,1,104,0,0,0}, {0,0,9,1,2,104,0,0,0}, QI_DO_NOTHING, {0,0,18,1,2,104,0,0,0}, QI_DO_CAL_DISABLE},
   {30, {0,0,20,1,2,104,0,0,0}, {0,0,9,2,2,104,0,0,0}, QI_DO_NOTHING, {0,0,18,2,2,104,0,0,0}, QI_DO_CAL_DISABLE},
   {30, {0,0,12,4,2,104,0,0,0}, {0,0,18,4,2,104,0,0,0}, QI_DO_CAL_DISABLE, {0,0,9,5,2,104,0,0,0}, QI_DO_NOTHING},
   {30, {0,0,20,6,2,104,0,0,0}, {0,0,9,7,2,104,0,0,0}, QI_DO_NOTHING, {0,0,18,7,2,104,0,0,0}, QI_DO_CAL_DISABLE},
   {30, {0,0,20,7,2,104,0,0,0}, {0,0,1,1,0,70,0,0,0}, QI_DO_NOTHING, {0,0,1,1,0,70,0,0,0}, -1},

   {-1, {0,0,0, 0,0,104, 0,0,0}, {0,0,0, 0,0,104, 0,0,0}, -1, {0,0,0, 0,0,104, 0,0,0}, -1}
};

static time_frame_entry_t time_frame_tests[] = {
/* year calendar */  {0, {0,0,0, 1,0,104, 0,0,0}, 3600, true},
                     {0, {0,30,23, 31,0,104, 0,0,0}, 3600, false},
                     {0, {0,0,12, 31,0,105, 0,0,0}, 3600, true},
                     {1, {0,0,0, 1,0,104, 0,0,0}, 3600, true},
                     {1, {0,30,23, 31,0,104, 0,0,0}, 3600, false},
                     {1, {0,0,12, 31,0,105, 0,0,0}, 3600, true},
                     {2, {0,0,0, 1,0,104, 0,0,0}, 3600, true},
                     {2, {0,30,23, 31,0,104, 0,0,0}, 3600, false},
                     {2, {0,0,12, 31,0,104, 0,0,0}, 6048000, false}, /* 70 days */
/* no calendar */    {7, {0,30,23, 31,0,104, 0,0,0}, 3600, true},
/* week calendar */  {8, {0,0,0, 1,0,104, 0,0,0}, 3600, false},
                     {8, {0,30,23, 31,0,104, 0,0,0}, 3600, false},
                     {8, {0,0,12, 31,0,105, 0,0,0}, 3600, false},
                     {9, {1,0,18, 12,5,105, 0,0,1}, 53999, false}, /* 15 hours minus one second */
                     {9, {1,0,18, 12,5,105, 0,0,1}, 53998, true},  /* 15 hours minus two seconds */
                     {9, {0,0,18, 12,5,105, 0,0,1}, 53999, false}, /* 15 hours minus one second */
/* mixed calendars */{13, {1,0,18, 2,2,104, 0,0,0}, 3600, true},
                     {13, {1,0,18, 15,1,104, 0,0,0}, 3600, false},
                     {-1, {0,0,0, 0,0,104, 0,0,0}, 0, false}
};

static void printDateError(time_t *when, struct tm *expected) {
   struct tm res;
   struct tm *result = localtime_r(when, &res);

   printf("wrong change date:\n");
   printf("expected: sec:%d min:%d hour:%d mday:%d mon:%d year:%d wday:%d yday:%d isdst:%d\n",
      expected->tm_sec, expected->tm_min, expected->tm_hour,
      expected->tm_mday, expected->tm_mon, expected->tm_year,
      expected->tm_wday, expected->tm_yday, expected->tm_isdst);
   printf("got     : sec:%d min:%d hour:%d mday:%d mon:%d year:%d wday:%d yday:%d isdst:%d\n",
      result->tm_sec, result->tm_min, result->tm_hour,
      result->tm_mday, result->tm_mon, result->tm_year,
      result->tm_wday, result->tm_yday, result->tm_isdst);
}

/**
 * @brief Build a calendar object the way qmaster does, through calendar_mod()
 * @param calendar the year and week calendar strings
 * @return the calendar, or an empty handle if calendar_mod() refused it
 */
static ocs::tom::ElementPtr<ocs::tom::CAL> createCalObject(cal_entry_t *calendar) {
   monitoring_t monitor;
   ocs::tom::ListPtr<ocs::tom::AN> answerList;

   sge_monitor_init(&monitor, "cal_test", NONE_EXT, NO_WARNING, NO_ERROR, nullptr);

   auto sourceCal = ocs::tom::ElementPtr<ocs::tom::CAL>::create();
   sourceCal->set<CAL_name>("test");
   sourceCal->set<CAL_year_calendar>(calendar->year_cal);
   sourceCal->set<CAL_week_calendar>(calendar->week_cal);

   auto destCal = ocs::tom::ElementPtr<ocs::tom::CAL>::create();

   if (0 != calendar_mod(nullptr, nullptr, &answerList, *destCal, *sourceCal, 1, "", "", nullptr,
                         ocs::gdi::Command::NONE, ocs::gdi::SubCommand::NONE, &monitor)) {
      answerList->print(stdout);
      destCal.reset();
      answerList.reset();
   }

   sourceCal.reset();
   sge_monitor_free(&monitor);
   return destCal;
}

/**
 * @brief Does a state change match the expected state and time?
 * @param stateObject the state change
 * @param state the expected state
 * @param time the expected time
 * @param elem_nr the position of the state change, for the message
 * @return true on a match
 */
static bool check_state_change(const ocs::tom::ConstElement<ocs::tom::CQU> stateObject, const uint32_t state,
                               struct tm *time, const int elem_nr) {
   if (stateObject.get<CQU_state>() != state) {
      printf("wrong state in state list (elem %d): expected %d, got %d\n",
             elem_nr, (int)state, (int)stateObject.get<CQU_state>());
      return false;
   }
   time_t expected = mktime(time);
   time_t result = sge_gmt64_to_time_t(stateObject.get<CQU_till>());
   if (result != expected) {
      printf("state list elem %d: ", elem_nr);
      printDateError(&result, time);
      return false;
   }
   return true;
}

/**
 * @brief Does the full state change list match the expected entries?
 * @param t the test entry holding the expected states and times
 * @param state_changes the state change list
 * @return true on a match
 */
static bool check_state_change_list(date_entry_t *t, const ocs::tom::ConstList<ocs::tom::CQU> state_changes) {
   int nr;
   if (t->state2 != -1) {
      if ((nr = state_changes.size()) != 2) {
         printf("wrong number of elements in state change list: expected 2, got %d\n", nr);
         return false;
      }
      ocs::tom::ConstElement<ocs::tom::CQU> state = state_changes.front();
      if (!check_state_change(state, t->state1, &t->result1, 1)) {
         return false;
      }
      state = state.next();
      return check_state_change(state, t->state2, &t->result2, 2);
   } else {
      if ((nr = state_changes.size()) != 1) {
         printf("wrong number of elements in state change list: expected 1, got %d\n", nr);
         return false;
      }
      ocs::tom::ConstElement<ocs::tom::CQU> state = state_changes.front();
      return check_state_change(state, t->state1, &t->result1, 1);
   }
}

/**
 * @brief Run one date/state scenario, printing diagnostics on failure
 * @param t the test entry
 * @param cal the calendar
 * @return true on pass
 */
static bool run_date_test(date_entry_t *t, cal_entry_t *cal) {
   auto destCal = createCalObject(cal);
   if (destCal == nullptr) {
      printf("createCalObject failed\n");
      return false;
   }

   bool ok = false;
   time_t when = 0;
   time_t now = mktime(&t->now);

   uint64_t now64 = sge_time_t_to_gmt64(now);
   const auto [current_state, when64, state_changes_list] = calender_state_changes(*destCal, &now64);
   when = sge_gmt64_to_time_t(when64);

   if ((int)current_state != t->state1) {
      printf("wrong state: expected %d, got %d\n", t->state1, (int)current_state);
   } else if (when != mktime(&t->result1)) {
      printDateError(&when, &t->result1);
   } else {
      ok = check_state_change_list(t, state_changes_list);
   }

   return ok;
}

/**
 * @brief Run one time-frame scenario
 * @param t the test entry
 * @param cal the calendar
 * @return true when open/closed matches the expectation
 */
static bool run_time_frame_test(time_frame_entry_t *t, cal_entry_t *cal) {
   auto destCal = createCalObject(cal);
   if (destCal == nullptr) {
      printf("createCalObject failed\n");
      return false;
   }

   uint64_t start_time = sge_time_t_to_gmt64(mktime(&t->start_time));
   bool result = calendar_open_in_time_frame(*destCal, start_time, sge_gmt32_to_gmt64(t->duration));
   bool ok = (t->open == result);
   if (!ok) {
      printf("wrong state for time frame: expected %d, got %d\n", (int)t->open, (int)result);
   }

   return ok;
}

/** @brief Check that a calendar never has more than one pending timed event
 *
 * calendar_arm_timer() is called when a calendar is added or modified, when one of its
 * events is delivered, and when a queue instance gets the calendar assigned. Delivering an
 * event recomputes the state of every queue instance using the calendar, so the events must
 * not accumulate: a cluster queue with many queue instances would otherwise repeat that
 * sweep once per queue instance, and would keep doing so for every further state change.
 */
static bool run_calendar_timer_test() {
   bool ok = true;
   int pending;

   te_init();

   // no calendar has been armed yet
   if ((pending = te_delete_one_time_event(TYPE_CALENDAR_EVENT, 0, 0, "cal_a")) != 0) {
      printf("expected no pending event for \"cal_a\", got %d\n", pending);
      ok = false;
   }

   // arming the same calendar again replaces its event instead of adding one
   calendar_arm_timer("cal_a", sge_time_t_to_gmt64(1000000));
   calendar_arm_timer("cal_a", sge_time_t_to_gmt64(1000060));
   calendar_arm_timer("cal_a", sge_time_t_to_gmt64(1000120));

   // a different calendar keeps a timer of its own
   calendar_arm_timer("cal_b", sge_time_t_to_gmt64(1000180));

   if ((pending = te_delete_one_time_event(TYPE_CALENDAR_EVENT, 0, 0, "cal_a")) != 1) {
      printf("expected 1 pending event for \"cal_a\", got %d\n", pending);
      ok = false;
   }
   if ((pending = te_delete_one_time_event(TYPE_CALENDAR_EVENT, 0, 0, "cal_b")) != 1) {
      printf("expected 1 pending event for \"cal_b\", got %d\n", pending);
      ok = false;
   }

   return ok;
}

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `PASS`/`FAIL` with the test's id and label and counts the failure, so
 * a run reports every problem rather than stopping at the first.
 *
 * @param id the test number, printed as `[Tnn]`
 * @param label what the check is about, printed on failure
 * @param expr the condition that must hold
 */
#define CHECK(id, label, expr) \
   do { \
      if (!(expr)) { \
         printf("FAIL  [T%02d] %s\n", (id), (label)); \
         ++s_fail; \
      } else { \
         printf("ok    [T%02d] %s\n", (id), (label)); \
      } \
   } while (0)

/**
 * @brief Run the checks of the calendar module test
 * @param argc unused
 * @param argv unused
 * @return 0 if every check holds, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_qmaster_calendar");
   component_set_daemonized(true);
   ocs::module_test::install_gcs_model();

   char label[256];
   int id = 1;

   printf("\n--- date/state tests ---\n");
   for (int i = 0; tests[i].cal_nr != -1; i++) {
      int c = tests[i].cal_nr;
      snprintf(label, sizeof(label), "cal[%d] %d.%d.%d %02d:%02d - %s",
               c,
               tests[i].now.tm_mday, tests[i].now.tm_mon + 1,
               tests[i].now.tm_year + 1900,
               tests[i].now.tm_hour, tests[i].now.tm_min,
               calendars[c].description);
      CHECK(id++, label, run_date_test(&tests[i], &calendars[c]));
   }

   printf("\n--- time-frame tests ---\n");
   for (int i = 0; time_frame_tests[i].cal_nr != -1; i++) {
      int c = time_frame_tests[i].cal_nr;
      snprintf(label, sizeof(label), "tf[%d] %d.%d.%d %02d:%02d dur=%us expect=%s - %s",
               c,
               time_frame_tests[i].start_time.tm_mday,
               time_frame_tests[i].start_time.tm_mon + 1,
               time_frame_tests[i].start_time.tm_year + 1900,
               time_frame_tests[i].start_time.tm_hour,
               time_frame_tests[i].start_time.tm_min,
               time_frame_tests[i].duration,
               time_frame_tests[i].open ? "open" : "closed",
               calendars[c].description);
      CHECK(id++, label, run_time_frame_test(&time_frame_tests[i], &calendars[c]));
   }

   printf("\n--- calendar timer tests ---\n");
   CHECK(id++, "a calendar has at most one pending timed event", run_calendar_timer_test());

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}