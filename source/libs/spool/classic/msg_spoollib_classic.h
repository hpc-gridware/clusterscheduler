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
 *  Portions of this software are Copyright (c) 2024-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Message catalogue of the classic spooling backend
 */

#include <cinttypes>

// clang-format off

#define MSG_CONFIG_READINGIN_S                        _MESSAGE(61000, _("Reading in " SFN "."))
#define MSG_CONFIG_FAILEDREMOVINGSCRIPT_SS            _MESSAGE(61001, _("failed removing script of bad jobfile (reason: " SFN "): please delete " PFQMAX " manually"))
#define MSG_CONFIG_REMOVEDSCRIPTOFBADJOBFILEX_S       _MESSAGE(61002, _("removed script of bad jobfile " PFQMAX))
#define MSG_CONFIG_NODIRECTORY_S                      _MESSAGE(61003, _(SFQ " is no directory - skipping the entry"))
#define MSG_CONFIG_CANTFINDSCRIPTFILE_U               _MESSAGE(61004, _("can't find script file for job " sge_u32 " - deleting"))
#define MSG_CONFIG_JOBFILEXHASWRONGFILENAMEDELETING_U _MESSAGE(61005, _("job file \"" sge_u32 "\" has wrong file name - deleting"))
#define MSG_CONFIG_JOBSPOOLINGLONGDELAY_UUF           _MESSAGE(61006, _("spooling job " sge_u32 "." sge_u32 " took %f seconds"))
#define MSG_SPOOLCLASSIC_CANNOTREADDIR_SS             _MESSAGE(61007, _("can't read directory " PFNMAX ": " SFN))
#define MSG_SPOOLCLASSIC_NOJOBDIR_S                   _MESSAGE(61008, _(SFQ " in the job spool directory is no job - skipping the entry"))
// clang-format on
