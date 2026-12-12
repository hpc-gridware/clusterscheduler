#pragma once
/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *   Copyright: 2001 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Declarations, states and events of the advance reservation object
 *
 * @see sge_advance_reservation.cc
 */

#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_CK.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_US.h"

#include "sgeobj/tom/ocs_tom_ARA.h"
#include "sgeobj/sge_answer.h"

/// The `-w` letters an advance reservation accepts, in the order of the values below
#define AR_OPTION_VERIFY_STR "ev"
/// Values for `AR_verify`, i.e. how far `qrsub -w` goes
enum {
   AR_ERROR_VERIFY = 0, ///< `-w e` reject a reservation that cannot be granted
   AR_JUST_VERIFY       ///< `-w v` only verify, do not create the reservation
};

/**
 * @brief AR states for `AR_state`
 *
 * @warning Append new states **below** the existing ones: the value is written
 *          into the reporting and accounting files, so renumbering would need
 *          update procedures for both. `ocs_ar_state_letter` has to be changed
 *          alongside.
 */
typedef enum {
   AR_UNKNOWN = 0,  ///< should never be seen; only used for variable initialisation

   AR_WAITING,      ///< `w` granted but start time not reached
   AR_RUNNING,      ///< `r` start time reached
   AR_EXITED,       ///< `x` end time reached and doing cleanup
   AR_DELETED,      ///< `d` deleted manually
   AR_ERROR,        ///< `E` became invalid and start time is reached
   AR_WARNING       ///< `W` became invalid but start time not reached
} ar_state_t;

/**
 * @brief AR event types which trigger state changes
 *
 * @warning Append new events **below** the existing ones; the value reaches
 *          the reporting and accounting files, as with @ref ar_state_t.
 */
typedef enum {
   ARL_UNKNOWN = 0, ///< should never be seen; only used for variable initialisation

   ARL_CREATION,           ///< incoming request to create a new ar object
   ARL_STARTTIME_REACHED,  ///< start time reached
   ARL_ENDTIME_REACHED,    ///< end time reached
   ARL_UNSATISFIED,        ///< resources are unsatisfied
   ARL_OK,                 ///< resources are OK after they were unsatisfied
   ARL_TERMINATED,         ///< ar object deleted
   ARL_DELETED             ///< the object was removed from the master list

   /* append new events below! otherwise update procedures for reporting an accounting 
    * have to be written*/

} ar_state_event_t;

bool
ar_validate(ocs::tom::Element<ocs::tom::AR> ar, ocs::tom::ListPtr<ocs::tom::AN> *alpp, bool in_master, bool is_spool,
            ocs::tom::ConstList<ocs::tom::CQ> master_cqueue_list,
            ocs::tom::ConstList<ocs::tom::HGRP> master_hgroup_list,
            ocs::tom::ConstList<ocs::tom::CE> master_centry_list,
            ocs::tom::ConstList<ocs::tom::CK> master_ckpt_list,
            ocs::tom::ConstList<ocs::tom::PE> master_pe_list, ocs::tom::ConstList<ocs::tom::US> master_userset_list);

ar_state_event_t 
ar_get_event_from_string(const char *string);

const char *
ar_get_string_from_event(ar_state_event_t event);

const char *ocs_ar_state_letter(ar_state_t state);
// bridge for qrstat and the reporting until they are converted (CS-3463)
void ar_state2dstring(ar_state_t state, dstring *state_as_string);

bool sge_ar_has_errors(ocs::tom::ConstElement<ocs::tom::AR> ar);

namespace ocs {
   /** @brief What the text of a `qrdel` argument names (CS-3466) */
   enum class ArIdText {
      Id,           ///< an advance reservation id: a decimal number from 0 to UINT32_MAX
      Name,         ///< any other text, an advance reservation name or name pattern for verify_str_key()
      OutOfRange,   ///< a decimal number beyond UINT32_MAX, also with whitespace or a '+'
      Invalid       ///< a negative number, or a text that starts with a digit and is no decimal number ("0x10", "12x")
   };
}

/**
 * @brief Tell whether the text of a `qrdel` argument is an advance reservation id or a name
 *
 * An id is a decimal number; leading and trailing whitespace and one leading `+` are allowed (see
 * ocs::uti::parse_number()). A name cannot start with a digit, so a text that does and is no decimal number is
 * invalid, and so is a negative number.
 *
 * @param text the text, may be nullptr
 * @param[out] id receives the id if the text is one; unchanged otherwise
 * @return what the text is; ocs::ArIdText::Invalid for nullptr
 *
 * @note MT-NOTE: ocs_ar_id_parse() is MT safe
 */
[[nodiscard]] ocs::ArIdText
ocs_ar_id_parse(const char *text, uint32_t &id);
