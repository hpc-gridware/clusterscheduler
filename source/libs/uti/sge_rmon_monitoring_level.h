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
 * @brief The per-layer debug level bitmask used by the rmon macros
 */

#include <sys/types.h>

/// Number of layers debugging can be switched on for, and the size of monitoring_level::ml
constexpr int N_LAYER = 8;

/* different layers for monitoring; the letter is the one the user types in a
 * debug level string, e.g. "t" turns on the top layer */
#define TOP_LAYER        0 ///< general code, selected by `t`
#define TOM_LAYER        1 ///< the list library of the typed object model, selected by `c`
#define BASIS_LAYER      2 ///< low level helpers, selected by `b`
#define COMMT_LAYER      3 ///< the transport part of the communication library (TCP framework, connection and
                           ///< thread handling), selected by `n`; was the layer of the qmon GUI before CS-3534
#define UNUSED0_LAYER    4 ///< unused; kept so the layer numbering stays stable
#define COMMD_LAYER      5 ///< the API and message part of the communication library, selected by `h`
#define GDI_LAYER        6 ///< the GDI request layer, selected by `a`
#define PACK_LAYER       7 ///< the packing library, selected by `p`

/* different classes of monitoring messages */
#define TRACE            1 ///< function entry and exit tracing, selected by `t`
#define INFOPRINT        2 ///< explicit debug messages, selected by `i`

/// Which message classes are switched on, per layer
struct monitoring_level {
   u_long ml[N_LAYER]; ///< one bitmask of message classes per layer, indexed by the `*_LAYER` constants
};

/// State of monitoring in a process, the values of #rmon_mtype
enum : u_long {
   RMON_NONE = 0,  ///< monitoring off
   RMON_LOCAL = 1  ///< monitoring on
};

/// whether monitoring is on in this process (#RMON_LOCAL) or off (#RMON_NONE), set by rmon_mopen(),
/// rmon_enable() and rmon_disable(); read without a lock, see the MT notes in sge_rmon_macros.cc
extern u_long rmon_mtype;

/// currently enabled debug classes per layer, read without a lock like #rmon_mtype
extern monitoring_level RMON_DEBUG_ON;

/**
 * @brief Check whether a debug class is switched on for a layer
 *
 * Inline, because every DENTER, DPRINTF and DTRACE asks it, also while tracing is off. While it was a function
 * in another translation unit, each of them cost a call and the compiler had to assume that the call changes
 * global memory. Always inlined, also in Debug builds.
 *
 * @param layer debug layer, one of the `*_LAYER` constants
 * @param debug_class debug class, #TRACE or #INFOPRINT
 * @return 1 if monitoring is on and @p debug_class is switched on for @p layer, else 0
 *
 * @note MT-NOTE: rmon_condition() is MT safe with exceptions, see the introduction in sge_rmon_macros.cc
 */
[[gnu::always_inline]] inline int
rmon_condition(const int layer, const int debug_class) {
   return (rmon_mtype != RMON_NONE && (static_cast<u_long>(debug_class) & RMON_DEBUG_ON.ml[layer]) != 0) ? 1 : 0;
}

int rmon_mliszero(const monitoring_level *);

void rmon_mlclr(monitoring_level *);

u_long rmon_mlgetl(const monitoring_level *, int);

void rmon_mlputl(monitoring_level *, int, u_long);
