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
 *  Portions of this code are Copyright 2011 Univa Inc.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Complex entries: the definitions of the resources jobs request
 *
 * A complex entry (`CE`) defines one resource - its type, how a request
 * is compared against what is offered, whether a job may request it, and
 * whether it is consumed. The same element is reused for a *request*, where
 * the value is what the job asked for rather than what is defined.
 *
 * Some resources are built in rather than configured; #host_resource and
 * #queue_resource map those onto the host and queue attributes they are read
 * from.
 *
 * @see sge_centry.h
 */

#include <cctype>
#include <cstring>
#include <cfloat>
#include <limits>
#include <cinttypes>
#include <string>

#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_log.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_stdlib.h"

#include "tom/ocs_Types.h"

#include "sched/msg_schedd.h"

#include "sgeobj/sge_resource_quota.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_ulong.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_centry_rsmap.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/ocs_parse_util.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "sgeobj/tom/ocs_tom_ACELIST.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_RESL.h"
#include "sgeobj/tom/ocs_tom_RQS.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "msg_common.h"
#include "uti/ocs_Bits.h"
#include "uti/sge.h"

#include "sge_centry_rsmap.h"

/// Debug layer the complex entry traces are written to
#define CENTRY_LAYER BASIS_LAYER

/// Number of elements in #host_resource
const int max_host_resources = 29;
/// The built in resources every execution host reports
const struct queue2cmplx host_resource[] = {
        {"arch",             0, 0, 0, ocs::CEntry::Type::STR},
        {"cpu",              0, 0, 0, ocs::CEntry::Type::DOUBLE},
        {"load_avg",         0, 0, 0, ocs::CEntry::Type::DOUBLE},
        {"load_long",        0, 0, 0, ocs::CEntry::Type::DOUBLE},
        {"load_medium",      0, 0, 0, ocs::CEntry::Type::DOUBLE},
        {"load_short",       0, 0, 0, ocs::CEntry::Type::DOUBLE},
        {"mem_free",         0, 0, 0, ocs::CEntry::Type::MEM},
        {"mem_total",        0, 0, 0, ocs::CEntry::Type::MEM},
        {"mem_used",         0, 0, 0, ocs::CEntry::Type::MEM},
        {"min_cpu_inter",    0, 0, 0, ocs::CEntry::Type::TIME},
        {"np_load_avg",      0, 0, 0, ocs::CEntry::Type::DOUBLE},
        {"np_load_long",     0, 0, 0, ocs::CEntry::Type::DOUBLE},
        {"np_load_medium",   0, 0, 0, ocs::CEntry::Type::DOUBLE},
        {"np_load_short",    0, 0, 0, ocs::CEntry::Type::DOUBLE},
        {"num_proc",         0, 0, 0, ocs::CEntry::Type::INT},
        {"swap_free",        0, 0, 0, ocs::CEntry::Type::MEM},
        {"swap_rate",        0, 0, 0, ocs::CEntry::Type::MEM},
        {"swap_rsvd",        0, 0, 0, ocs::CEntry::Type::MEM},
        {"swap_total",       0, 0, 0, ocs::CEntry::Type::MEM},
        {"swap_used",        0, 0, 0, ocs::CEntry::Type::MEM},
        {"virtual_free",     0, 0, 0, ocs::CEntry::Type::MEM},
        {"virtual_total",    0, 0, 0, ocs::CEntry::Type::MEM},
        {"virtual_used",     0, 0, 0, ocs::CEntry::Type::MEM},
        {"display_win_gui",  0, 0, 0, ocs::CEntry::Type::BOOL},
        {LOAD_ATTR_CORES,    0, 0, 0, ocs::CEntry::Type::INT},
        {LOAD_ATTR_SOCKETS,  0, 0, 0, ocs::CEntry::Type::INT},
        {LOAD_ATTR_THREADS,  0, 0, 0, ocs::CEntry::Type::INT},
        {LOAD_ATTR_TOPOLOGY, 0, 0, 0, ocs::CEntry::Type::STR},
        {LOAD_ATTR_DEVICES,  0, 0, 0, ocs::CEntry::Type::RESTR}
};

/// Number of elements in #queue_resource
const int max_queue_resources = 24;
/// The queue attributes that are also visible as complex entries
const struct queue2cmplx queue_resource[] = {
        {"qname",            QU_qname,            0,                   0,              ocs::CEntry::Type::STR},
        {"hostname",         QU_qhostname,        0,                   0,              ocs::CEntry::Type::HOST},
        {"slots",            QU_job_slots,        0,                   0,              ocs::CEntry::Type::INT},
        {"tmpdir",           QU_tmpdir,           0,                   0,              ocs::CEntry::Type::STR},
        {"seq_no",           QU_seq_no,           0,                   0,              ocs::CEntry::Type::INT},
        {"rerun",            QU_rerun,            0,                   0,              ocs::CEntry::Type::BOOL},
        {"calendar",         QU_calendar,         CQ_calendar,         ASTR_value,     ocs::CEntry::Type::STR}, /* value is SGE_STRING */
        {"s_rt",             QU_s_rt,             CQ_s_rt,             ATIME_value,    ocs::CEntry::Type::TIME}, /* value is SGE_STRING */
        {"h_rt",             QU_h_rt,             CQ_h_rt,             ATIME_value,    ocs::CEntry::Type::TIME}, /* value is SGE_STRING */
        {"s_cpu",            QU_s_cpu,            CQ_s_cpu,            ATIME_value,    ocs::CEntry::Type::TIME}, /* value is SGE_STRING */
        {"h_cpu",            QU_h_cpu,            CQ_h_cpu,            ATIME_value,    ocs::CEntry::Type::TIME}, /* value is SGE_STRING */
        {"s_fsize",          QU_s_fsize,          CQ_s_data,           AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"h_fsize",          QU_h_fsize,          CQ_h_fsize,          AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"s_data",           QU_s_data,           CQ_s_data,           AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"h_data",           QU_h_data,           CQ_h_data,           AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"s_stack",          QU_s_stack,          CQ_s_stack,          AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"h_stack",          QU_h_stack,          CQ_h_stack,          AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"s_core",           QU_s_core,           CQ_s_core,           AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"h_core",           QU_h_core,           CQ_h_core,           AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"s_rss",            QU_s_rss,            CQ_s_rss,            AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"h_rss",            QU_h_rss,            CQ_h_rss,            AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"s_vmem",           QU_s_vmem,           CQ_s_vmem,           AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"h_vmem",           QU_h_vmem,           CQ_h_vmem,           AMEM_value,     ocs::CEntry::Type::MEM}, /* value is SGE_STRING */
        {"min_cpu_interval", QU_min_cpu_interval, CQ_min_cpu_interval, AINTER_value,   ocs::CEntry::Type::TIME}  /* value is SGE_STRING */
};

/**
 * @brief Look a built in resource up in #host_resource or #queue_resource
 *
 * @param name the resource name, not its shortcut
 * @param queue true to search the queue resources, false for the host ones
 * @param[out] field receives the attribute within the queue instance; may be nullptr
 * @param[out] cqfld receives the cluster queue attribute; may be nullptr
 * @param[out] valfld receives the value field within the cluster queue sublist; may be nullptr
 * @param[out] type receives the resource's type; may be nullptr
 * @return the index in the array, or -1 when the name is not a built in resource
 */
int get_rsrc(const char *name, bool queue, int *field, int *cqfld, int *valfld, ocs::CEntry::Type *type) {
   int pos = 0;
   const struct queue2cmplx *rlist;
   int nitems;

   if (queue) {
      rlist = &queue_resource[0];
      nitems = max_queue_resources;
   } else {
      rlist = &host_resource[0];
      nitems = max_host_resources;
   }

   for (; pos < nitems; pos++) {
      if (strcmp(name, rlist[pos].name) == 0) {
         if (field) *field = rlist[pos].field;
         if (cqfld) *cqfld = rlist[pos].cqfld;
         if (valfld) *valfld = rlist[pos].valfld;
         if (type) *type = rlist[pos].type;
         return 0;
      }
   }

   return -1;
}

/**
 * @brief Fill and check the attribute
 *
 * Parses the value of a request or a complex value according to its type, stores the amount in
 * CE_doubleval and resolves a host name in place.
 *
 * @param this_elem CE element, this object will be checked and filled
 * @param answer_list answer list, receives the error message
 * @param allow_empty_boolean true replaces a nullptr value of a boolean
 *                            attribute with "true"; false treats it as an error
 * @param allow_neg_consumable true allows a negative value for a consumable
 *                             resource; false makes the function return -1 for one
 *
 * @return 0 on success, -1 on error; the error message is written into @p answer_list
 */
int centry_fill_and_check(const ocs::tom::Element<ocs::tom::CE> this_elem, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                          const bool allow_empty_boolean, const bool allow_neg_consumable) {
   DENTER(CENTRY_LAYER);
   std::string tmp; // the reason a value does not parse, a std::string since CS-3424
   const char *name, *s;
   ocs::CEntry::Type type;
   double dval;
   int ret, allow_infinity;

   name = this_elem.get<CE_name>();
   s = this_elem.get<CE_stringval>();
   DPRINTF("   ===> centry_fill_and_check(%s, %s)\n", name, s);
   /* allow infinity for non-consumables only */
   allow_infinity = (this_elem.get<CE_consumable>() != CONSUMABLE_NO) ? 0 : 1;

   if (s == nullptr) {
      if (allow_empty_boolean &&
          static_cast<ocs::CEntry::Type>(this_elem.get<CE_valtype>()) == ocs::CEntry::Type::BOOL) {
         this_elem.set<CE_stringval>("TRUE");
         s = this_elem.get<CE_stringval>();
      } else {
/*          ERROR(MSG_CPLX_VALUEMISSING_S, name); */
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, MSG_CPLX_VALUEMISSING_S, name);
         DRETURN(-1);
      }
   }

   switch (type = static_cast<ocs::CEntry::Type>(this_elem.get<CE_valtype>())) {
      case ocs::CEntry::Type::RSMAP:
      case ocs::CEntry::Type::INT:
      case ocs::CEntry::Type::TIME:
      case ocs::CEntry::Type::MEM:
      case ocs::CEntry::Type::BOOL:
      case ocs::CEntry::Type::DOUBLE: {
         // A resource map request may carry a bracketed parameter list after the amount,
         // "gpu=4[id=gpu1*,same=id]". The whole string stays in CE_stringval - that is what
         // carries the parameters on - but only the text in front of the bracket is the amount.
         // Everything downstream reads the amount from CE_doubleval, so this is the one place
         // that has to know where it ends. Only the value handed to the parser differs; the
         // checks below apply to a resource map like to any other numeric type.
         std::string amount_buf;
         const char *amount = s;
         if (type == ocs::CEntry::Type::RSMAP) {
            const char *bracket = strchr(s, '[');
            if (bracket != nullptr) {
               amount_buf.assign(s, bracket - s);
               amount = amount_buf.c_str();
            }
         }

         if (!extended_parse_ulong_val(&dval, nullptr, type, amount, tmp, allow_infinity, false)) {
/*             ERROR(MSG_CPLX_WRONGTYPE_SSS, name, s, tmp); */
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, MSG_ATTRIB_XISNOTAY_SS,
                                    name, tmp.c_str());
            DRETURN(-1);
         }
         DPRINTF("   ===> centry_fill_and_check(%s, %s), dval = %f\n", name, s, dval);
         this_elem.set<CE_doubleval>(dval);

         /* Neither MEM nor TIME values are normalized here.
          *
          * CS-2014 normalized both, so that job requests differing only in the
          * notation used ("80G" and "85899345920", "1:00:00" and "3600") end up
          * in the same category. But this function rewrites CE_stringval, i.e.
          * the value that is STORED and that every plain client prints back.
          * Plain output has to show what the user wrote -- qstat, qhost, qrsh
          * and qquota do not normalize, and only the JSON and XML renderings may
          * show a normalized value, and only when it is asked for.
          *
          * The normalization therefore belongs to the one place that needs a
          * canonical form: ocs_unparse_resource_list_append() in sge_job.cc,
          * which builds the category string from CE_doubleval.
          *
          * CE_doubleval is set above for every numeric type, so anything that
          * needs the value rather than its notation reads that field and is
          * unaffected by this.
          */

         /* also the CE_defaultval must be parsable for numeric types */
         if ((s=this_elem.get<CE_defaultval>())
            && !parse_ulong_val(&dval, nullptr, type, s, tmp)) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, MSG_CPLX_WRONGTYPE_SSS,
                                    name, s, tmp.c_str());
            DRETURN(-1);
         }

         /* negative values are not allowed for consumable attributes */
         if (!allow_neg_consumable && (this_elem.get<CE_consumable>() != CONSUMABLE_NO)
             && this_elem.get<CE_doubleval>() < (double)0.0) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, MSG_CPLX_ATTRIBISNEG_S, name);

            DRETURN(-1);
         }
         break;
      }
      case ocs::CEntry::Type::HOST:
         /* resolve hostname and store it */
         ret = ocs_resolve_host<CE_stringval>(this_elem);
         if (ret != CL_RETVAL_OK) {
            if (ret == CL_RETVAL_GETHOSTNAME_ERROR) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_SGETEXT_CANTRESOLVEHOST_S, s);
            } else {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_SGETEXT_INVALIDHOST_S, s);
            }
            DRETURN(-1);
         }
         break;
      case ocs::CEntry::Type::STR:
      case ocs::CEntry::Type::CSTR:
      case ocs::CEntry::Type::RESTR:
         /* no restrictions - so everything is ok */
         break;

      default:
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                 MSG_SGETEXT_UNKNOWN_ATTR_TYPE_U, static_cast<uint32_t>(type));
         DRETURN(-1);
   }

   DRETURN(0);
}


/**
 * @brief The symbol a relational operator is written as
 *
 * @param op one of the `CMPLX*_OP` values
 * @return the symbol, e.g. `>=`
 */
const char *
map_op2str(uint32_t op) {
   static const char *opv[] = {
      "??",
      "==",  /* CMPLXEQ_OP */
      ">=",  /* CMPLXGE_OP */
      ">",   /* CMPLXGT_OP */
      "<",   /* CMPLXLT_OP */
      "<=",  /* CMPLXLE_OP */
      "!=",  /* CMPLXNE_OP */
      "EXCL" /* CMPLXEXCL_OP */
   };

   if (op < CMPLXEQ_OP || op > CMPLXEXCL_OP) {
      op = 0;
   }
   return opv[op];
}

/**
 * @brief The word a requestable setting is written as
 *
 * @param op one of the `REQU_*` values
 * @return the word, e.g. `FORCED`
 */
const char *
map_req2str(uint32_t op) {
   static const char *opv[] = {
      "??",
      "NO",       /* REQU_NO */
      "YES",      /* REQU_YES */
      "FORCED",   /* REQU_FORCED */
   };

   if (op < REQU_NO || op > REQU_FORCED) {
      op = 0;
   }
   return opv[op];
}

/**
 * @brief Map to consumable string
 *
 * maps int representation of CONSUMABLE to string
 *
 * @param op CONSUMABLE_*
 *
 * @return string representation of consumable definition
 *
 * @note MT-NOTE: map_consumable2str() is not safe
 */
const char *map_consumable2str(uint32_t op) {
   static const char *opv[] = {
      "NO",       /* CONSUMABLE_NO */
      "YES",      /* CONSUMABLE_YES */
      "JOB",      /* CONSUMABLE_JOB */
      "HOST",     /* CONSUMABLE_HOST */
   };

   if (op > CONSUMABLE_HOST) {
      op = CONSUMABLE_NO;
   }
   return opv[op];
}

/**
 * @brief The name a resource type is written as
 *
 * @param type the type
 * @return the name, e.g. `MEMORY`
 */
const char *
map_type2str(ocs::CEntry::Type type) {
   static const char *typev[] = {
      "??????",
      "INT",      /*  1 ocs::CEntry::Type::INT */
      "STRING",   /*  2 ocs::CEntry::Type::STR */
      "TIME",     /*  3 ocs::CEntry::Type::TIME */
      "MEMORY",   /*  4 ocs::CEntry::Type::MEM */
      "BOOL",     /*  5 ocs::CEntry::Type::BOOL */
      "CSTRING",  /*  6 ocs::CEntry::Type::CSTR */
      "HOST",     /*  7 ocs::CEntry::Type::HOST */
      "DOUBLE",   /*  8 ocs::CEntry::Type::DOUBLE */
      "RESTRING", /*  9 ocs::CEntry::Type::RESTR */
      "RSMAP",    /* 10 ocs::CEntry::Type::RSMAP */

      "TYPE_ACC", /* 11 TYPE_ACC */
      "TYPE_LOG"  /* 12 TYPE_LOG */
   };

   if (type < ocs::CEntry::Type::FIRST || type > ocs::CEntry::Type::TYPE_LAST) {
      type = ocs::CEntry::Type::NONE;
   }
   return typev[static_cast<uint32_t>(type)];
}

/**
 * @brief Create a preinitialized centry element
 *
 * Create a preinitialized centry element with the given "name".
 *
 * @param answer_list AN, receives an error when @p name is nullptr
 * @param name full name
 *
 * @return the CE element, or an empty handle when @p name is nullptr
 */
ocs::tom::ElementPtr<ocs::tom::CE>
centry_create(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *name) {
   DENTER(CENTRY_LAYER);

   ocs::tom::ElementPtr<ocs::tom::CE> ret;

   if (name != nullptr) {
      ret = ocs::tom::ElementPtr<ocs::tom::CE>::create();
      ret->set<CE_name>(name);
      ret->set<CE_shortcut>(name);
      ret->set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::INT));
      ret->set<CE_relop>(CMPLXLE_OP);
      ret->set<CE_requestable>(REQU_NO);
      ret->set<CE_consumable>(CONSUMABLE_NO);
      ret->set<CE_defaultval>("0");
      ret->set<CE_urgency_weight>("0");
      ocs_centry_fill_default(*ret);
   } else {
      answer_list_add_sprintf(answer_list, STATUS_ERROR1, ANSWER_QUALITY_ERROR,
                              MSG_INAVLID_PARAMETER_IN_S, __func__);
   }
   DRETURN(ret);
}

/**
 * @brief Whether a list of requests or of configured values names a complex entry
 *
 * An entry names the complex it is a value of. A resource map names further ones in the characteristics of its ids,
 * `gpu=2(gpu0[memory=40G] gpu1[memory=80G])`, and a request for it in its parameters, `gpu=1[memory=40G]`.
 *
 * @param list the requests or values (CE), may be an empty handle
 * @param centry the complex entry
 * @return true if an entry of the list names it
 *
 * @note MT-NOTE: ocs_centry_list_names_complex() is MT safe
 */
bool
ocs_centry_list_names_complex(const ocs::tom::ConstList<ocs::tom::CE> list,
                              const ocs::tom::ConstElement<ocs::tom::CE> centry) {
   DENTER(CENTRY_LAYER);

   const char *name = centry.get<CE_name>();
   const char *shortcut = centry.get<CE_shortcut>();
   for (const auto entry : list) {
      if (sge_strnullcmp(entry.get<CE_name>(), name) == 0) {
         DRETURN(true);
      }
      for (const auto id : entry.get<CE_resource_map_list>()) {
         if (id.find_first_in<RESL_properties, CE_name>(name)) {
            DRETURN(true);
         }
      }
      for (const std::string &param : ocs_centry_rsmap_request_complexes(entry)) {
         if (param == name || (shortcut != nullptr && param == shortcut)) {
            DRETURN(true);
         }
      }
   }

   DRETURN(false);
}

/**
 * @brief The complexes a request needs and that are not defined
 *
 * @param request the request (CE)
 * @param master_centry_list the defined complex entries
 * @return the name of the requested complex when that is missing, otherwise the missing ones among those the
 *         parameters of a resource map request name; empty when nothing is missing
 *
 * @note MT-NOTE: ocs_centry_request_missing_complexes() is MT safe
 */
std::vector<std::string>
ocs_centry_request_missing_complexes(const ocs::tom::ConstElement<ocs::tom::CE> request,
                                     const ocs::tom::ConstList<ocs::tom::CE> master_centry_list) {
   DENTER(CENTRY_LAYER);

   std::vector<std::string> missing;
   const char *name = request.get<CE_name>();
   const auto definition = centry_list_locate(master_centry_list, name);
   if (!definition) {
      missing.emplace_back(name);
   } else if (static_cast<ocs::CEntry::Type>(definition.get<CE_valtype>()) == ocs::CEntry::Type::RSMAP) {
      for (std::string &param : ocs_centry_rsmap_request_complexes(request)) {
         if (!centry_list_locate(master_centry_list, param.c_str())) {
            missing.push_back(std::move(param));
         }
      }
   }

   DRETURN(missing);
}

/**
 * @brief Whether an advance reservation needs a complex entry
 *
 * That is the case when it requests the complex, also as a characteristic of a resource map, or when it holds an
 * amount because of the default request of a consumable. The reservation also keeps the fixed values its hosts and
 * queue instances had when it was granted, and an entry with the amount 0 for a consumable without a default request.
 * They do not count, a job in the reservation can do without them.
 *
 * @param ar the advance reservation
 * @param centry the complex entry
 * @return true if the reservation needs it
 */
static bool
ocs_ar_is_centry_referenced(const ocs::tom::ConstElement<ocs::tom::AR> ar,
                            const ocs::tom::ConstElement<ocs::tom::CE> centry) {
   DENTER(CENTRY_LAYER);

   const char *name = centry.get<CE_name>();
   if (ocs_centry_list_names_complex(ar.get<AR_resource_list>(), centry)) {
      DRETURN(true);
   }
   if (centry.get<CE_consumable>() != CONSUMABLE_NO) {
      for (const auto host : ar.get<AR_reserved_hosts>()) {
         const auto held = host.find_first_in<EH_consumable_config_list, CE_name>(name);
         if (held && held.get<CE_doubleval>() != 0.0) {
            DRETURN(true);
         }
      }
      for (const auto queue : ar.get<AR_reserved_queues>()) {
         const auto held = queue.find_first_in<QU_consumable_config_list, CE_name>(name);
         if (held && held.get<CE_doubleval>() != 0.0) {
            DRETURN(true);
         }
      }
   }

   DRETURN(false);
}

/**
 * @brief Is centry element referenced?
 *
 * Is the centry element referenced in the scheduler configuration, a cluster queue, a host, a resource quota set or
 * an advance reservation? They are checked in this order, and the message names the first reference found. Of the
 * advance reservations it names all, because each of them has to be deleted before the complex can be.
 *
 * @param centry CE element
 * @param answer_list AN list, receives an info message naming the reference
 * @param master_cqueue_list CQ list, may be an empty handle
 * @param master_exechost_list EH list, may be an empty handle
 * @param master_rqs_list RQS list, may be an empty handle
 * @param master_ar_list AR list, may be an empty handle
 *
 * @return true if the complex entry is referenced, else false
 */
bool centry_is_referenced(const ocs::tom::ConstElement<ocs::tom::CE> centry,
                          ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                          const ocs::tom::ConstList<ocs::tom::CQ> master_cqueue_list,
                          const ocs::tom::ConstList<ocs::tom::EH> master_exechost_list,
                          const ocs::tom::ConstList<ocs::tom::RQS> master_rqs_list,
                          const ocs::tom::ConstList<ocs::tom::AR> master_ar_list) {
   DENTER(CENTRY_LAYER);

   bool ret = false;
   const char *centry_name = centry.get<CE_name>();

   if (sconf_is_centry_referenced(centry)) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                              ANSWER_QUALITY_INFO,
                              MSG_CENTRYREFINSCONF_S, centry_name);
      ret = true;
   }
   if (!ret) {
      /* fix for bug 6422335
       * check the cq configuration for centry references instead of qinstances
       */
      for (const auto cqueue : master_cqueue_list) {
         for (const auto cel : cqueue.get<CQ_consumable_config_list>()) {
            if (ocs_centry_list_names_complex(cel.get<ACELIST_value>(), centry)) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                       ANSWER_QUALITY_INFO,
                                       MSG_CENTRYREFINQUEUE_SS,
                                       centry_name,
                                       cqueue.get<CQ_name>());
               ret = true;
               break;
            }
         }
         if (ret) {
            break;
         }
      }
   }
   if (!ret) {
      for (const auto host : master_exechost_list) {
         if (host_is_centry_referenced(host, centry)) {
            const char *host_name = host.get<EH_name>();

            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                    ANSWER_QUALITY_INFO,
                                    MSG_CENTRYREFINHOST_SS,
                                    centry_name, host_name);
            ret = true;
            break;
         }
      }
   }
   if (!ret) {
      for (const auto rqs : master_rqs_list) {
         if (sge_centry_referenced_in_rqs(rqs, centry)) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                    ANSWER_QUALITY_INFO,
                                    MSG_CENTRYREFINRQS_SS,
                                    centry_name, rqs.get<RQS_name>());
            ret = true;
            break;
         }
      }
   }
   if (!ret) {
      std::string ar_ids;
      for (const auto ar : master_ar_list) {
         if (ocs_ar_is_centry_referenced(ar, centry)) {
            if (!ar_ids.empty()) {
               ar_ids.append(", ");
            }
            ocs::uti::append_number(ar_ids, ar.get<AR_id>());
         }
      }
      if (!ar_ids.empty()) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_INFO, MSG_CENTRYREFINAR_SS, centry_name,
                                 ar_ids.c_str());
         ret = true;
      }
   }

   DRETURN(ret);
}


/**
 * @brief Append the value of a complex entry as its type is written
 *
 * A time as `h:mm:ss`, a memory size with its unit, anything else in the `%f` format, see ocs_double_append().
 *
 * @param out the string to append to; its content is kept
 * @param this_elem CE element, may be an empty handle, nothing is appended then
 * @return @p out
 *
 * @note MT-NOTE: ocs_centry_resource_append() is MT safe
 */
std::string &ocs_centry_resource_append(std::string &out, const ocs::tom::ConstElement<ocs::tom::CE> this_elem) {
   if (this_elem) {
      ocs_double_append(out, this_elem.get<CE_doubleval>(),
                        static_cast<ocs::CEntry::Type>(this_elem.get<CE_valtype>()));
   }
   return out;
}


/**
 * @brief Find Centry element
 *
 * Find the CEntry element with "name" in "this_list", by its name first and then by its shortcut.
 *
 * @param this_list CE list, may be an empty handle
 * @param name name or shortcut of a CE entry, may be nullptr
 *
 * @return CE element, or an empty handle
 */
ocs::tom::ConstElement<ocs::tom::CE> centry_list_locate(const ocs::tom::ConstList<ocs::tom::CE> this_list,
                                                        const char *name) {
   DENTER(CENTRY_LAYER);

   ocs::tom::ConstElement<ocs::tom::CE> ret = nullptr;

   if (this_list && name != nullptr) {
      ret = this_list.find_first<CE_name>(name);
      if (!ret) {
         ret = this_list.find_first<CE_shortcut>(name);
      }
   }
   DRETURN(ret);
}

/**
 * @brief Find Centry element in a writable list
 *
 * As the read-only form: by its name first and then by its shortcut.
 *
 * @param this_list CE list, may be an empty handle
 * @param name name or shortcut of a CE entry, may be nullptr
 *
 * @return CE element, writable as the list is, or an empty handle
 */
ocs::tom::Element<ocs::tom::CE> centry_list_locate(const ocs::tom::List<ocs::tom::CE> this_list, const char *name) {
   const auto ret = centry_list_locate(ocs::tom::ConstList<ocs::tom::CE>(this_list), name);
   return ocs::tom::Element<ocs::tom::CE>::from_typed(const_cast<ocs::tom::ElementData *>(ret.raw()));
}


/**
 * @brief Sort a CE list by CE_name, ascending
 *
 * @param this_list CE list, may be an empty handle
 *
 * @return always true
 */
bool centry_list_sort(const ocs::tom::List<ocs::tom::CE> this_list) {
   DENTER(CENTRY_LAYER);

   this_list.sort<ocs::tom::asc<CE_name>>();
   DRETURN(true);
}


/**
 * @brief Initialize double from string
 *
 * Initialize all double values contained in "this_list" from their CE_stringval.
 *
 * @param this_list CE list, may be an empty handle
 */
void centry_list_init_double(const ocs::tom::List<ocs::tom::CE> this_list) {
   DENTER(CENTRY_LAYER);
   for (const auto centry : this_list) {
      double new_val = 0.0; // parse_ulong_val will not set it for all data types!
      parse_ulong_val(&new_val, nullptr, static_cast<ocs::CEntry::Type>(centry.get<CE_valtype>()),
                      centry.get<CE_stringval>());
      centry.set<CE_doubleval>(new_val);
   }
   DRETURN_VOID;
}


/**
 * @brief Keep one request of an attribute that is requested by its shortcut and by its full name
 *
 * A shortcut and the full name name the same attribute, but they are different keys until the shortcut is
 * replaced; replacing it would then put the full name into the list twice. As for a name given twice, the later
 * request wins: an earlier entry with the full name is removed, and if the entry with the full name comes later,
 * the shortcut entry is removed instead. A name given twice under the same spelling does not reach this
 * function: the input paths keep it once (CS-3053), so one entry is all there is to remove.
 *
 * @param this_list the request list, CE
 * @param entry the entry carrying the shortcut, an element of @p this_list
 * @param full_name the full name of the attribute
 * @return true if @p entry was removed, false if it stays and gets the full name
 */
static bool
ocs_centry_list_drop_earlier_request(const ocs::tom::List<ocs::tom::CE> this_list,
                                     const ocs::tom::Element<ocs::tom::CE> entry, const char *full_name) {
   bool entry_seen = false;
   for (const auto other : this_list) {
      if (other == entry) {
         entry_seen = true;
      } else if (const char *other_name = other.get<CE_name>();
                 other_name != nullptr && strcmp(other_name, full_name) == 0) {
         // the loop ends here, so erasing does not disturb the iteration
         if (entry_seen) {
            this_list.erase(entry);
            return true;
         }
         this_list.erase(other);
         return false;
      }
   }
   return false;
}

/**
 * @brief Fills and checks list of complex entries
 *
 * This function fills a given list of complex entries with missing
 * attributes which can be found in the complex. It checks also
 * wether the given in the centry_list-List are valid.
 *
 * Every entry is visited, also after a failure. An entry which cannot be filled in is marked
 * by setting its CE_valtype to 0, which is never a valid type, so that a consumer can tell it
 * apart from a filled one. This matters because the amount is kept in CE_doubleval, which is
 * not spooled and is 0 for an entry read back from the spool: without the marker an unfilled
 * entry would look like a request for nothing.
 *
 * @param[in,out] this_list resources as complex list CE, may be an empty handle; the entries are filled in
 *        place, a shortcut is replaced by the full name, and of a shortcut and its full name requested together
 *        only the later stays
 * @param answer_list answer list
 * @param master_centry_list the global complex list, CE
 * @param allow_non_requestable needed for qstat -l or qmon customize dialog
 * @param allow_empty_boolean true replaces a nullptr value of a boolean
 *                            attribute with "true"; false treats it as an error
 * @param allow_neg_consumable true allows a negative value for a consumable
 *                             resource; false makes the function return -1 for one
 *
 * @return 0 on success, -1 on an error, whose message is added to answer_list
 */
int centry_list_fill_request(const ocs::tom::List<ocs::tom::CE> this_list, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                             const ocs::tom::ConstList<ocs::tom::CE> master_centry_list,
                             const bool allow_non_requestable, const bool allow_empty_boolean,
                             const bool allow_neg_consumable) {
   DENTER(TOP_LAYER);
   int ret = 0;

   /* An entry which cannot be filled in is marked by clearing its CE_valtype, and the loop
    * carries on with the remaining ones. Marking matters because the amount lives in
    * CE_doubleval, which is not spooled and is therefore 0 on a request read back from the
    * spool: an unfilled entry would otherwise look like a request for nothing, match every
    * host and book nothing. CE_valtype is spooled and is never legitimately 0, so it is a
    * sentinel the scheduler can test - see ri_time_by_slots().
    *
    * Carrying on rather than returning at the first failure is what makes the marking
    * complete; entries behind the failing one would otherwise keep their spooled valtype and
    * be indistinguishable from filled ones. Callers see the same -1 as before.
    */
   auto next = this_list.front();
   while (const auto entry = next) {
      next = entry.next();
      const char *name = entry.get<CE_name>();

      const auto cep = centry_list_locate(master_centry_list, name);
      if (cep) {
         uint32_t requestable = cep.get<CE_requestable>();
         if (!allow_non_requestable && requestable == REQU_NO) {
/*             ERROR(MSG_SGETEXT_RESOURCE_NOT_REQUESTABLE_S, name); */
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_SGETEXT_RESOURCE_NOT_REQUESTABLE_S, name);
            entry.set<CE_valtype>(0);
            ret = -1;
            continue;
         }

         /* replace name in request/threshold/consumable list,
            it may have been a shortcut */
         const char *full_name = cep.get<CE_name>();
         if (strcmp(name, full_name) != 0 && ocs_centry_list_drop_earlier_request(this_list, entry, full_name)) {
            // a later request names the same attribute, by its full name or by its shortcut; it wins
            continue;
         }
         entry.set<CE_name>(full_name);

         /* we found the right complex attrib */
         /* so we know the type of the requested data */
         entry.set<CE_valtype>(cep.get<CE_valtype>());

         /* we also know whether it is a consumable attribute */
         entry.set<CE_consumable>(cep.get<CE_consumable>());

         if (centry_fill_and_check(entry, answer_list, allow_empty_boolean, allow_neg_consumable)) {
            /* no error msg here - centry_fill_and_check() makes it */
            entry.set<CE_valtype>(0);
            ret = -1;
            continue;
         }

         /* RSMAP entries may carry per-instance characteristics on
            RESL_properties. Resolve them against the master centry list,
            populate valtype, and type-check each value. */
         if (static_cast<ocs::CEntry::Type>(entry.get<CE_valtype>()) == ocs::CEntry::Type::RSMAP) {
            if (!centry_check_rsmap_characteristics(answer_list, entry, master_centry_list)) {
               entry.set<CE_valtype>(0);
               ret = -1;
               continue;
            }
         }

         /* A request may carry a bracketed parameter list after the amount. Validate it here,
            which is the choke point every request passes: submit, AR submit, the spool read,
            and the -l filters of the clients. */
         if (!centry_rsmap_check_request_params(answer_list, entry, master_centry_list)) {
            entry.set<CE_valtype>(0);
            ret = -1;
            continue;
         }
      } else {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                 MSG_SGETEXT_UNKNOWN_RESOURCE_S, name);
         entry.set<CE_valtype>(0);
         ret = -1;
         continue;
      }
   }

   DRETURN(ret);
}


/**
 * @brief Parse the default value of a complex definition once and keep the result (CS-459)
 *
 * The default request of a complex is needed on hot paths - every scheduling decision and every
 * debit of a job that does not request the complex. Instead of parsing CE_defaultval there each
 * time, qmaster calls this function wherever a complex definition is created, modified or read
 * from the spool, and the readers take CE_default_doubleval.
 *
 * A missing default, the default of a string type and a default which does not parse give
 * CE_default_doubleval 0, i.e. no default request (centry_elem_validate() refuses a numeric
 * default which does not parse).
 *
 * @param centry the complex definition (CE) to fill
 * @return true when the default value parsed as a value of the complex's type
 */
bool
ocs_centry_fill_default(const ocs::tom::Element<ocs::tom::CE> centry) {
   DENTER(CENTRY_LAYER);

   double dval = 0.0;
   const char *defaultval = centry.get<CE_defaultval>();
   const auto type = static_cast<ocs::CEntry::Type>(centry.get<CE_valtype>());
   const bool parsed = defaultval != nullptr && parse_ulong_val(&dval, nullptr, type, defaultval) != 0;

   centry.set<CE_default_doubleval>(parsed ? dval : 0.0);

   DRETURN(parsed);
}

/**
 * @brief fill in configuration attributes into a list of complex attributes
 *
 * The function makes sure that all configuration attributes of objects in a CE list
 * are properly filled in.
 * The actual configuration values are taken from the complex definition (the master_centry_list).
 * An entry the complex definition does not know is left as it is.
 *
 * @param centry_list CE list to fill in, may be an empty handle
 * @param master_centry_list the complex definition, CE
 */
void centry_list_fill_config(const ocs::tom::List<ocs::tom::CE> centry_list,
                             const ocs::tom::ConstList<ocs::tom::CE> master_centry_list) {
   for (const auto centry : centry_list) {
      const auto master_centry = centry_list_locate(master_centry_list, centry.get<CE_name>());
      if (master_centry) {
         centry.set<CE_name>(master_centry.get<CE_name>());
         centry.set<CE_shortcut>(master_centry.get<CE_shortcut>());
         centry.set<CE_valtype>(master_centry.get<CE_valtype>());
         centry.set<CE_relop>(master_centry.get<CE_relop>());
         centry.set<CE_requestable>(master_centry.get<CE_requestable>());
         centry.set<CE_consumable>(master_centry.get<CE_consumable>());
         centry.set<CE_defaultval>(master_centry.get<CE_defaultval>());
         centry.set<CE_urgency_weight>(master_centry.get<CE_urgency_weight>());
         centry.set<CE_default_doubleval>(master_centry.get<CE_default_doubleval>());
      }
   }
}


/**
 * @brief May a job request a specific queue?
 *
 * Decided by whether the `qname` complex entry is requestable, which an
 * administrator can turn off to stop users from bypassing the scheduler.
 *
 * @param this_list the complex entries to look in, CE, may be an empty handle
 * @return true when `qname` exists and is requestable
 */
bool centry_list_are_queues_requestable(const ocs::tom::ConstList<ocs::tom::CE> this_list) {
   DENTER(CENTRY_LAYER);

   bool ret = false;

   if (this_list) {
      const auto centry = centry_list_locate(this_list, "qname");

      if (centry) {
         ret = (centry.get<CE_requestable>() != REQU_NO) ? true : false;
      }
   }
   DRETURN(ret);
}

/**
 * @brief Append a complex entry list as `name=value` pairs, separated by commas
 *
 * @param out the string to append to; its content is kept
 * @param this_list the entries to render, CE, may be an empty handle; `NONE` for no entries
 * @return @p out
 *
 * @note MT-NOTE: ocs_centry_list_append() is MT safe
 */
std::string &ocs_centry_list_append(std::string &out, const ocs::tom::ConstList<ocs::tom::CE> this_list) {
   DENTER(CENTRY_LAYER);

   bool printed = false;

   for (const auto elem : this_list) {
      if (printed) {
         out.push_back(',');
      }
      // "%s" keeps the "(null)" glibc prints for an entry without a name
      ocs::uti::sprintf_append(out, "%s=", elem.get<CE_name>());
      if (const char *value = elem.get<CE_stringval>(); value != nullptr) {
         out.append(value);
      }
      printed = true;
   }
   if (!printed) {
      out.append(NONE_STR);
   }
   DRETURN(out);
}


/**
 * @brief Append a complex entry list sorted by name, as `name=value` pairs separated by commas and ended by a newline
 *
 * The list itself is sorted by CE_name first. The text is the one of uni_print_list() (`NONE` for an empty
 * handle); unlike ocs_centry_list_append() the list is sorted and the text ends with a newline.
 *
 * The text has no length limit; the former centry_list_append_to_string() wrote into a fixed size buffer and gave
 * an empty text for a list that did not fit (CS-3559).
 *
 * @param[in,out] out the string to append to; its content is kept, nothing is appended if the list cannot be
 *                    printed (as the buffer was left empty before)
 * @param this_list the entries to render, CE, may be an empty handle; sorted in place
 * @return 0 on success, the non-zero result of uni_print_list() otherwise
 */
int ocs_centry_list_sorted_append(std::string &out, const ocs::tom::List<ocs::tom::CE> this_list) {
   DENTER(TOP_LAYER);

   int attr_fields[] = {CE_name, CE_stringval, 0};
   const char *attr_delis[] = {"=", ",", "\n"};

   this_list.sort<ocs::tom::asc<CE_name>>();

   ocs::OutputBuffer text;
   const int ret = uni_print_list(text, this_list, attr_fields, attr_delis, 0);
   if (ret == 0) {
      out.append(text.view());
   }
   DRETURN(ret);
}


/**
 * @brief return the next "name=value" token of a resource request string
 *
 * Behaves like strtok over "," and " ", with one difference: a separator inside a bracketed
 * block is payload rather than a separator, so a value may contain one. Two kinds of value
 * need that. A resource map request carries its parameters in brackets,
 *
 *     -l 'gpu=4[id=gpu1*,same=id]',mem=2G
 *
 * where only the second comma separates two requests; and a string type may be matched with a
 * character class, "-l h='node[1,2]'", which the old splitting tore in half. The configuration
 * reader is bracket depth aware for the same reason, see sge_flatfile.cc.
 *
 * An unbalanced "[" swallows the rest of the string, which then fails as one malformed
 * request rather than being silently split into two.
 *
 * @param pos - in/out: scan position in a writable copy of the request string. Tokens are
 *              terminated in place, so the buffer is modified. Set to nullptr when exhausted.
 * @return the next token, or nullptr
 */
static char *
request_next_token(char **pos) {
   char *p = *pos;

   if (p == nullptr) {
      return nullptr;
   }

   // skip separators in front of the token, as strtok does
   while (*p == ',' || *p == ' ') {
      p++;
   }
   if (*p == '\0') {
      *pos = nullptr;
      return nullptr;
   }

   char *token = p;
   int depth = 0;
   while (*p != '\0') {
      if (*p == '[') {
         depth++;
      } else if (*p == ']' && depth > 0) {
         depth--;
      } else if (depth == 0 && (*p == ',' || *p == ' ')) {
         break;
      }
      p++;
   }

   if (*p == '\0') {
      *pos = nullptr;
   } else {
      *p = '\0';
      *pos = p + 1;
   }

   return token;
}

/**
 * @brief Parse a `name=value,name=value` list into complex entries
 *
 * A name given twice keeps one entry, with the later value.
 *
 * @todo CLEANUP: add an answer_list for the error messages, which are only logged
 *
 * @param[in] complex_attributes the list the parsed entries are added to, taken over;
 *                               a new list is created when it is an empty handle
 * @param str the text to parse
 * @param check_value true to reject a missing value; false makes a missing value TRUE
 * @return the resulting list, or an empty handle when the text could not be parsed;
 *         @p complex_attributes is freed then
 *
 * @note MT-NOTE: centry_list_parse_from_string() is MT safe
 */
ocs::tom::ListPtr<ocs::tom::CE>
centry_list_parse_from_string(ocs::tom::ListPtr<ocs::tom::CE> &&complex_attributes, const char *str,
                              const bool check_value) {
   DENTER(TOP_LAYER);

   char *cp;
   auto ret = std::move(complex_attributes);

   /* allocate space for attribute list if no list is passed */
   if (!ret) {
      ret = ocs::tom::ListPtr<ocs::tom::CE>::create("qstat_l_requests");
      if (!ret) {
         ERROR(SFNMAX, MSG_PARSE_NOALLOCATTRLIST);
         DRETURN(ocs::tom::ListPtr<ocs::tom::CE>());
      }
   }
   const auto list = *ret;

   /* tokens are terminated in place, so work on a copy of the caller's string; nullptr parses like "" */
   std::string buffer{str != nullptr ? str : ""};
   char *pos = buffer.data();

   /* buffer now points to the attr=value pairs */
   while ((cp = request_next_token(&pos)) != nullptr) {
      const char *attr = cp;
      char *value = strchr(cp, '=');
      if (value != nullptr) {
         *value++ = 0;
      }

      if (attr == nullptr || *attr == '\0') {
         ERROR(MSG_SGETEXT_UNKNOWN_RESOURCE_S, "");
         DRETURN(ocs::tom::ListPtr<ocs::tom::CE>());
      }

      /*
       * If no default value was specified then use TRUE
       */
      if (!check_value && value == nullptr) {
         value = (char*)TRUE_STR;
      } else if (check_value && (value == nullptr || *value == '\0')) {
         ERROR(MSG_CPLX_VALUEMISSING_S, attr);
         DRETURN(ocs::tom::ListPtr<ocs::tom::CE>());
      }

      /* create new element, fill in the values and append it */
      auto complex_attribute = list.find_first<CE_name>(attr);
      if (!complex_attribute) {
         complex_attribute = list.emplace_back<CE_name>(attr);
      }

      complex_attribute.set<CE_stringval>(value);
   }

   DRETURN(ret);
}


/**
 * @brief Collapse repeated requests for the same resource
 *
 * The last value for a name wins, which is what a user writing the same
 * `-l` option twice expects.
 *
 * @param[in,out] this_list the request list to compress, CE
 */
void centry_list_remove_duplicates(const ocs::tom::List<ocs::tom::CE> this_list) {
   DENTER(TOP_LAYER);
   this_list.keep_last<CE_name>();
   DRETURN_VOID;
}


/**
 * @brief Validates a element and checks for duplicates
 *
 * Checks weather the configuration within the new centry is okay or not.
 * A centry is valid, when it satisfies the following rules:
 *     name 	  : has to be unique
 *     Short cu  : has to be unique
 *     Type	     : every type from the list (string, host, cstring, int,
 *                                           double, boolean, memory, time)
 *     Consumable : can only be defined for: int, double, memory, time, RSMAP
 *     Relational operator:
 *     - for consumables:              only <=
 *     - for non consumables:
 *        - string, host, cstring:     only ==, !=
 *        - boolean:	                  only ==
 *        - int, double, memory, time: ==, !=, <=, <, =>, >
 *     Requestable	   : for all attribute
 *     default value 	: has to parse as a value of the type for every numeric type; for a
 *                       non consumable it has to be 0 (NONE for string types), for a consumable
 *                       requestable NO it must not be 0, for requestable FORCED it must be 0
 * A RSMAP must be a consumable.
 * The type for build in attributes is not allowed to be changed!
 * When no centy list is passed in, the check for uniqie name and
 * short cuts is skipt.
 *
 * @param centry the CE element, which should be validated
 * @param centry_list if not an empty handle, the function checks, if the centry element is already in the list
 * @param answer_list contains the error messages
 *
 * @return false on error (the answer_list contains the error message), true if okay
 */
bool centry_elem_validate(const ocs::tom::ConstElement<ocs::tom::CE> centry,
                          const ocs::tom::ConstList<ocs::tom::CE> centry_list,
                          ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   uint32_t relop = centry.get<CE_relop>();
   auto type = static_cast<ocs::CEntry::Type>(centry.get<CE_valtype>());
   const char *attrname = centry.get<CE_name>();
   const char *temp;
   bool ret = true;

   switch (type) {
      case ocs::CEntry::Type::RSMAP:
      case ocs::CEntry::Type::INT:
      case ocs::CEntry::Type::MEM:
      case ocs::CEntry::Type::DOUBLE:
      case ocs::CEntry::Type::TIME:
         if (relop == CMPLXEXCL_OP) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_MUST_BOOL_TO_BE_EXCL_S, attrname);
            ret = false;
         }
         break;

      case ocs::CEntry::Type::STR:
      case ocs::CEntry::Type::CSTR:
      case ocs::CEntry::Type::RESTR:
      case ocs::CEntry::Type::HOST:
         if (!(relop == CMPLXEQ_OP || relop == CMPLXNE_OP)) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_INVALID_CENTRY_TYPE_RELOP_S, attrname);
            ret = false;
         }
         if (centry.get<CE_consumable>()) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_INVALID_CENTRY_CONSUMABLE_TYPE_SS, attrname,
                                    map_type2str(type));
            ret = false;
         }
         break;

      case ocs::CEntry::Type::BOOL:
         if (relop != CMPLXEQ_OP && relop != CMPLXEXCL_OP) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_INVALID_CENTRY_TYPE_RELOP_S, attrname);
            ret = false;
         }
         if (centry.get<CE_consumable>() && relop != CMPLXEXCL_OP) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_INVALID_CENTRY_EXCL_S, attrname);
            ret = false;
         }
         if (relop == CMPLXEXCL_OP && !centry.get<CE_consumable>()) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_EXCL_MUST_BE_CONSUMABLE_S, attrname);
            ret = false;
         }

         break;

      default: /* error unknown type */
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                 MSG_SGETEXT_UNKNOWN_ATTR_TYPE_U, static_cast<uint32_t>(type));
         ret = false;
         break;
   }

   /* A default request is applied to jobs which did not ask for the resource at all, so a
      parameter list in it would hand them a constraint they never requested. It is also never
      evaluated: the scheduler parses the default value as a plain number, which fails, and the
      default is then dropped as "value is 0" without a word. Refuse it instead.

      This is checked here rather than with the other default value checks below because those
      only run for a consumable which is requestable NO or FORCED, and for a non consumable -
      and a resource map is always consumable, so the ordinary configuration, requestable YES,
      reaches none of them. */
   bool rsmap_default_has_params = false;
   if (static_cast<ocs::CEntry::Type>(centry.get<CE_valtype>()) == ocs::CEntry::Type::RSMAP) {
      const char *defaultval = centry.get<CE_defaultval>();
      if (defaultval != nullptr && strchr(defaultval, '[') != nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                 MSG_RSMAP_DEFAULT_HAS_PARAMS_SS, attrname, defaultval);
         rsmap_default_has_params = true;
         ret = false;
      }
   }

   {
      double dval;
      std::string error_msg; // a std::string since CS-3424

      /* donot allow REQUESTABLE for "tmpdir" attribute, refer CR6650497 */
      if (!strcmp(attrname, "tmpdir") && centry.get<CE_requestable>() != REQU_NO) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_CENTRY_NOTREQUESTABLE_S, attrname);
         ret = false;

      }

      if (centry.get<CE_consumable>()) {

         if (relop != CMPLXEXCL_OP && relop != CMPLXLE_OP) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                    MSG_INVALID_CENTRY_CONSUMABLE_RELOP_S, attrname);
            ret = false;
         }

         if (centry.get<CE_requestable>() == REQU_NO) {
            if (!parse_ulong_val(&dval, nullptr, type, centry.get<CE_defaultval>(), error_msg)) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_INVALID_CENTRY_PARSE_DEFAULT_SS, attrname, error_msg.c_str());
               ret = false;
            }
            if (dval == 0) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_INVALID_CENTRY_CONSUMABLE_REQ1_S, attrname);
               ret = false;
            }
         } else if (centry.get<CE_requestable>() == REQU_FORCED) {
            if (!parse_ulong_val(&dval, nullptr, type, centry.get<CE_defaultval>(), error_msg)) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_INVALID_CENTRY_PARSE_DEFAULT_SS, attrname, error_msg.c_str());
               ret = false;
            }
            if (dval != 0) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_INVALID_CENTRY_CONSUMABLE_REQ2_S, attrname);
               ret = false;
            }
         } else if (const char *defaultval = centry.get<CE_defaultval>();
                    defaultval != nullptr && !rsmap_default_has_params) {
            /* CS-459: requestable YES - any amount is a valid default, 0 included, but it has to parse,
               as it has to for requestable NO and FORCED. Before, nothing checked it. */
            if (!parse_ulong_val(&dval, nullptr, type, defaultval, error_msg)) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_INVALID_CENTRY_PARSE_DEFAULT_SS, attrname, error_msg.c_str());
               ret = false;
            }
         }
      } else if ((temp = centry.get<CE_defaultval>())) {

         switch (type) {
            case ocs::CEntry::Type::RSMAP:
            case ocs::CEntry::Type::INT:
            case ocs::CEntry::Type::TIME:
            case ocs::CEntry::Type::MEM:
            case ocs::CEntry::Type::BOOL:
            case ocs::CEntry::Type::DOUBLE:

               if (!parse_ulong_val(&dval, nullptr, type, temp, error_msg)) {
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                          MSG_INVALID_CENTRY_PARSE_DEFAULT_SS, attrname, error_msg.c_str());
                  ret = false;
               }

               /* accept non-zero default values for consumables only */
               if (dval != 0) {
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                          MSG_INVALID_CENTRY_DEFAULT_S, attrname);
                  ret = false;
               }

               break;
            case ocs::CEntry::Type::HOST:
            case ocs::CEntry::Type::STR:
            case ocs::CEntry::Type::RESTR:
            case ocs::CEntry::Type::CSTR:
               if (strcasecmp(temp, NONE_STR) != 0) {
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                          MSG_INVALID_CENTRY_DEFAULT_S, attrname);
                  ret = false;
               }
               break;
            default:
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_SGETEXT_UNKNOWN_ATTR_TYPE_U, static_cast<uint32_t>(type));
               ret = false;
         }
      }

      /* verify urgency always */
      if ((temp = centry.get<CE_urgency_weight>())) {
         switch (type) {
            case ocs::CEntry::Type::RSMAP:
            case ocs::CEntry::Type::INT:
            case ocs::CEntry::Type::TIME:
            case ocs::CEntry::Type::MEM:
            case ocs::CEntry::Type::BOOL:
            case ocs::CEntry::Type::DOUBLE:
            case ocs::CEntry::Type::HOST:
            case ocs::CEntry::Type::STR:
            case ocs::CEntry::Type::CSTR:
            case ocs::CEntry::Type::RESTR:
               if (!parse_ulong_val(&dval, nullptr, ocs::CEntry::Type::DOUBLE, temp, error_msg)) {
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                          MSG_INVALID_CENTRY_PARSE_URGENCY_SS, attrname, error_msg.c_str());
                  ret = false;
               }
               break;

            default:
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_SGETEXT_UNKNOWN_ATTR_TYPE_U, static_cast<uint32_t>(type));
               ret = false;
         }
      }
   }

   if (type == ocs::CEntry::Type::RSMAP) {
      // accumulate: this used to assign, which discarded every earlier failure in this
      // function for a resource map - an invalid relation operator, for instance, was
      // reported into the answer list and the complex was accepted anyway
      if (!centry_check_rsmap(answer_list, centry.get<CE_consumable>(), attrname)) {
         ret = false;
      }
   }


   /* check if it's a built-in value and if the type is correct */
   {
      int i;
      auto type = static_cast<ocs::CEntry::Type>(centry.get<CE_valtype>());
      for (i = 0; i < max_queue_resources; i++) {
         if (strcmp(queue_resource[i].name, attrname) == 0 &&
             queue_resource[i].type != type) {
            if ((queue_resource[i].type != ocs::CEntry::Type::STR &&
                 queue_resource[i].type != ocs::CEntry::Type::CSTR &&
                 queue_resource[i].type != ocs::CEntry::Type::RESTR) ||
                (type != ocs::CEntry::Type::CSTR && type != ocs::CEntry::Type::RESTR &&
                 type != ocs::CEntry::Type::STR)) {

               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_INVALID_CENTRY_TYPE_CHANGE_S, attrname);

               ret = false;
               break;
            }
         }
      }

      for (i = 0; i < max_host_resources; i++) {
         if (strcmp(host_resource[i].name, attrname) == 0 &&
             host_resource[i].type != type) {

            if ((host_resource[i].type != ocs::CEntry::Type::STR &&
                 host_resource[i].type != ocs::CEntry::Type::CSTR &&
                 host_resource[i].type != ocs::CEntry::Type::RESTR) ||
                (type != ocs::CEntry::Type::CSTR && type != ocs::CEntry::Type::RESTR &&
                 type != ocs::CEntry::Type::STR)) {

               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_INVALID_CENTRY_TYPE_CHANGE_S, attrname);

               ret = false;
               break;
            }
         }
      }
   }

   /* check for duplicates */
   if (centry_list) {
      const char *shortcut = centry.get<CE_shortcut>();
      const auto ce1 = centry_list_locate(centry_list, attrname);
      const auto ce2 = centry_list_locate(centry_list, shortcut);

      /*
       * if we already have a centry with this name or shortcut,
       * that is not the current centry -> cannot add/mod this one
       */
      if ((ce1 && ce1 != centry) ||
          (ce2 && ce2 != centry)) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                 ANSWER_QUALITY_ERROR,
                                 MSG_ANSWER_COMPLEXXALREADYEXISTS_SS,
                                 attrname, shortcut);
         ret = false;
      }
   }
   DRETURN(ret);
}


/**
 * @brief Compute urgency for a particular resource
 *
 * The urgency contribution for a particular resource 'name' is determined
 * based on the 'slot' amount and using 'value' as per slot request. The
 * urgency value in the 'centry' element is used.
 *
 * @param slots The slot amount assumed.
 * @param name The resource name.
 * @param value The per slot request.
 * @param centry The centry element (CE), may be an empty handle
 *
 * @return The resulting urgency contribution
 *
 * @note MT-NOTES: centry_urgency_contribution() is MT safe
 */
double centry_urgency_contribution(const int slots, const char *name, const double value,
                                   const ocs::tom::ConstElement<ocs::tom::CE> centry) {
   DENTER(TOP_LAYER);

   double contribution, weight;
   const char *strval;

   if (!centry ||
       !(strval = centry.get<CE_urgency_weight>()) ||
       !(parse_ulong_val(&weight, nullptr, ocs::CEntry::Type::INT, strval))) {
      DPRINTF("no contribution for attribute\n");
      DRETURN(0);
   }

   switch (const auto complex_type = static_cast<ocs::CEntry::Type>(centry.get<CE_valtype>())) {
      case ocs::CEntry::Type::RSMAP:
      case ocs::CEntry::Type::INT:
      case ocs::CEntry::Type::TIME:
      case ocs::CEntry::Type::MEM:
      case ocs::CEntry::Type::BOOL:
      case ocs::CEntry::Type::DOUBLE:
         contribution = value * weight * slots;
         DPRINTF("   %s: %7f * %7f * %d    ---> %7f\n", name, value, weight, slots, contribution);
         break;

      case ocs::CEntry::Type::STR:
      case ocs::CEntry::Type::CSTR:
      case ocs::CEntry::Type::HOST:
      case ocs::CEntry::Type::RESTR:
         contribution = weight;
         DPRINTF("   %s: using weight as contrib ---> %7f\n", name, weight);
         break;

   default:
      ERROR(MSG_SGETEXT_UNKNOWN_ATTR_TYPE_U, static_cast<uint32_t>(complex_type));
      contribution = 0;
      break;
   }

   DRETURN(contribution);
}

/**
 * @brief Is every entry of a list defined in the complex configuration?
 *
 * @param this_list the complex configuration to check against, CE
 * @param[out] answer_list receives the name of the first entry that is missing
 * @param centry_list the entries to look for, CE, may be an empty handle
 * @return true when all of them exist
 */
bool centry_list_do_all_exists(const ocs::tom::ConstList<ocs::tom::CE> this_list,
                               ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                               const ocs::tom::ConstList<ocs::tom::CE> centry_list) {
   DENTER(TOP_LAYER);

   bool ret = true;

   for (const auto centry : centry_list) {
      const char *name = centry.get<CE_name>();

      if (!centry_list_locate(this_list, name)) {
         answer_list_add_sprintf(answer_list, STATUS_EEXIST,
                                 ANSWER_QUALITY_ERROR,
                                 MSG_CQUEUE_UNKNOWNCENTRY_S, name);
         DTRACE;
         ret = false;
         break;
      }
   }
   DRETURN(ret);
}

/**
 * @brief Reject a request list that cannot work
 *
 * A `qname` request must not name a queue instance, and every value must be a valid expression.
 *
 * @param this_list the request list to check, CE, may be an empty handle
 * @param[out] answer_list receives the reason it was rejected
 * @return true when the list is usable
 */
bool centry_list_is_correct(const ocs::tom::ConstList<ocs::tom::CE> this_list,
                            ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   bool ret = true;

   if (this_list) {
      const auto centry = this_list.find_first<CE_name>("qname");

      if (centry) {
         const char *value = centry.get<CE_stringval>();

         if (strchr(value, (int) '@')) {
            answer_list_add_sprintf(answer_list, STATUS_EEXIST,
                                    ANSWER_QUALITY_ERROR,
                                    MSG_CENTRY_QINOTALLOWED);
            ret = false;
         }
      }
   }

/* do complex attributes syntax verification */
   if (ret) {
      for (const auto elem : this_list) {
         ret = object_verify_expression_syntax(elem, answer_list);
         if (!ret) {
            break;
         }
      }
   }
   DRETURN(ret);
}

/**
 * @brief Reject an object that refers to a resource the complex does not define
 *
 * A shortcut in the object's list is replaced by the full name.
 *
 * @param[out] alpp receives the name of the unknown resource
 * @param resource_list the resource list of the object to check, e.g. its QU_load_thresholds or
 *        EH_consumable_config_list; may be an empty handle
 * @param master_centry_list the defined complex entries, CE
 * @return 0 when every referenced resource exists, STATUS_EUNKNOWN otherwise
 */
int ensure_attrib_available(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::List<ocs::tom::CE> resource_list,
                            const ocs::tom::ConstList<ocs::tom::CE> master_centry_list) {
   DENTER(TOP_LAYER);
   int ret = 0;
   for (const auto attr : resource_list) {
      const char *name = attr.get<CE_name>();
      const auto centry = centry_list_locate(master_centry_list, name);

      if (!centry) {
         ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_GDI_NO_ATTRIBUTE_S, name != nullptr ? name : "<noname>");
         ret = STATUS_EUNKNOWN;
         break;
      } else {
         const char *fullname = centry.get<CE_name>();

         /*
          * Replace shortcuts by the fullname silently
          */
         if (strcmp(fullname, name) != 0) {
            attr.set<CE_name>(fullname);
         }
      }
   }
   DRETURN(ret);
}


/** @brief Adds the slot complex to the complex values
 *
 * The global and the template host are skipped: neither runs jobs, so neither
 * needs a slot count.
 *
 * @param ehost Host object (EH), may be an empty handle
 * @param processors how many processors the host reported, used as the default
 *                   slot count
 * @return an error status, or 0 on success
 */
int host_ensure_slots_are_defined(const ocs::tom::Element<ocs::tom::EH> ehost, uint32_t processors) {
   DENTER(TOP_LAYER);

   // Input argument incorrect
   if (!ehost) {
      DRETURN(STATUS_EUNKNOWN);
   }

   // No need to add slots to global host
   const char *name = ehost.get<EH_name>();
   if (strcmp(name, SGE_GLOBAL_NAME) == 0 || strcmp(name, SGE_TEMPLATE_NAME) == 0) {
      DRETURN(0);
   }

   // Complex is already there.
   const auto slots_complex = ehost.find_first_in<EH_consumable_config_list, CE_name>(SGE_ATTR_SLOTS);
   if (slots_complex) {
      DPRINTF("slots complex is already there\n");
      DRETURN(0);
   }

   if (processors == 0) {
      processors = std::numeric_limits<int>::max();
   }

   // Add the slot complex and use the given processors as value
   const auto new_entry = ehost.emplace_back_in<EH_consumable_config_list, CE_name>(SGE_ATTR_SLOTS);
   new_entry.set<CE_stringval>(std::to_string(processors).c_str());
   new_entry.set<CE_doubleval>(processors);

   DRETURN(0);
}


/**
 * @brief Is an operand of a load formula a number, as the scheduler reads it?
 *
 * The scheduler (scaled_mixed_load()) reads an operand as a number only when it starts with a digit or a
 * point, so a complex named "infiniband" is no number and "nan" or "inf" is neither a number nor, as a
 * rule, a complex.
 *
 * @param text the operand
 * @return true if @p text starts with a digit or a point and is a finite number as a whole
 */
static bool
ocs_load_formula_is_number(const char *const text) {
   // strict (CS-3472): sge_str_is_number() alone also took "nan", "inf" and " 2", which the scheduler then
   // evaluated to a nan or inf load -> the operand must start with a digit or a point, like in the scheduler
   return (std::isdigit(static_cast<unsigned char>(text[0])) != 0 || text[0] == '.') && sge_str_is_number(text);
}

/**
 * @brief Validates a load formula string
 *
 * Every term must name a numeric complex or be a number, a weight must be a number. With a @p centry_list, as
 * for a change by a client, a number starts with a digit or a point and is finite, as the scheduler reads it
 * (see ocs_load_formula_is_number()). Without one, as for a configuration read from the spool, a weight only
 * has to be a number for sge_str_is_number(): a configuration an earlier version stored with a weight `nan`
 * or `inf` is still read rather than replaced, and the scheduler evaluates it to the error load value.
 *
 * @param load_formula string that should be a valid load formula
 * @param answer_list error messages
 * @param centry_list list of defined complex values (CE); an empty handle skips the check of the
 *                    complex names
 * @param name the attribute the formula belongs to, used in error messages
 *
 * @return true if the formula is valid, false otherwise
 *
 * @note MT-NOTE: is MT-safe, works only on the passed in data
 */
bool validate_load_formula(const char *load_formula, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                           const ocs::tom::ConstList<ocs::tom::CE> centry_list, const char *name) {
   DENTER(TOP_LAYER);

   bool ret = true;

   /* Check for keyword 'none' */
   if (!strcasecmp(load_formula, NONE_STR)) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_NONE_NOT_ALLOWED_S, name);
      ret = false;
   }

   /* Check complex attributes and type */
   if (ret) {
      ocs::uti::Tokenizer terms{load_formula, "+-"};
      std::string fact_buffer;
      std::string weight_buffer;
      for (auto term = terms.next(); term && ret; term = terms.next()) {
         ocs::uti::Tokenizer factors{*term, "*"};
         const auto fact_token = factors.next();
         const auto weight_token = factors.next();
         const bool has_more_factors = factors.next().has_value();

         /* first factor has to be a complex attr */
         if (fact_token) {
            std::string_view fact_view = *fact_token;
            if (fact_view.find('$') != std::string_view::npos) {
               fact_view.remove_prefix(1);
            }
            fact_buffer.assign(fact_view);
            const char *const fact = fact_buffer.c_str();

            // in case the master list is available we can check that it is a complex name
            if (centry_list) {
               const auto cmplx_attr = centry_list_locate(centry_list, fact);

               if (cmplx_attr) {
                  const auto type = static_cast<ocs::CEntry::Type>(cmplx_attr.get<CE_valtype>());

                  if (type == ocs::CEntry::Type::STR || type == ocs::CEntry::Type::CSTR ||
                      type == ocs::CEntry::Type::HOST || type == ocs::CEntry::Type::RESTR) {
                     answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                             MSG_WRONGTYPE_ATTRIBUTE_SS, name, fact);
                     ret = false;
                  }
               } else if (!ocs_load_formula_is_number(fact)) {
                  answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                          MSG_NOTEXISTING_ATTRIBUTE_SS, name, fact);
                  ret = false;
               }
            }
         }
         /* is weighting factor a number? */
         if (weight_token) {
            weight_buffer.assign(*weight_token);
            const char *const next_fact = weight_buffer.c_str();
            if (centry_list ? !ocs_load_formula_is_number(next_fact) : !sge_str_is_number(next_fact)) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                       MSG_WEIGHTFACTNONUMB_SS, name, next_fact);
               ret = false;
            }
         }

         /* multiple weighting factors? */
         if (has_more_factors) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_MULTIPLEWEIGHTFACT_S, name);
            ret = false;
         }
      }
   }

   DRETURN(ret);
}


/**
 * @brief Search load formula for centry reference
 *
 * This function searches for a centry reference in the defined algebraic
 * expression
 *
 * @param load_formula load formula expression, may be nullptr
 * @param centry centry to search for (CE)
 *
 * @return true if referenced false if not referenced
 *
 * @note MT-NOTE: load_formula_is_centry_referenced() is MT safe
 */
bool load_formula_is_centry_referenced(const char *load_formula, const ocs::tom::ConstElement<ocs::tom::CE> centry) {
   DENTER(TOP_LAYER);

   bool ret = false;
   const char *centry_name = centry.get<CE_name>();

   if (load_formula == nullptr || centry_name == nullptr) {
      DRETURN(ret);
   }

   ocs::uti::Tokenizer terms{load_formula, "+-"};
   for (auto term = terms.next(); term && !ret; term = terms.next()) {
      ocs::uti::Tokenizer factors{*term, "*"};
      if (auto fact = factors.next()) {
         if (fact->find('$') != std::string_view::npos) {
            fact->remove_prefix(1);
         }
         if (*fact == centry_name) {
            ret = true;
         }
      }
   }

   DRETURN(ret);
}

/**
 * @brief Converts the double value of a resource or a resource quota limit to an unsigned 64 bit number
 *
 * The scheduler compares these values as doubles: a negative limit admits nothing, as a limit of 0 does. The plain
 * cast to uint64_t was undefined for a negative value and for one beyond 64 bit (CS-3494).
 *
 * @param value the value
 * @return 0 for a negative value or nan, UINT64_MAX for a value of 2^64 or more, the value without its fraction
 *         otherwise
 */
uint64_t
ocs_centry_value_to_uint64(const double value) {
   // 2^64, the first value beyond uint64_t
   constexpr double uint64_limit = 18446744073709551616.0;
   if (!(value > 0.0)) {
      return 0;
   }
   if (value >= uint64_limit) {
      return UINT64_MAX;
   }
   return static_cast<uint64_t>(value);
}

/**
 * @brief Append the value of a resource and report where it came from
 *
 * A resource can be defined at several layers; this appends the value that
 * actually applies and reports, through `dominant`, which layer and kind it came
 * from - see the `DOMINANT_*` bits.
 *
 * @param[out] out receives the value as text, appended
 * @param rep the resource element to read (CE)
 * @param[out] dominant receives the `DOMINANT_*` bits
 * @param[out] dbl_value receives the value as a double, may be nullptr
 * @param[out] uint64_value receives the value as an unsigned integer, clamped by ocs_centry_value_to_uint64(), may
 *                          be nullptr
 * @return false if the resource is of a string type and has no value (nothing is appended then; the former C
 *         string buffer form returned nullptr), true otherwise
 *
 * @note MT-NOTE: ocs_centry_dominant_value_append() is MT safe
 */
bool ocs_centry_dominant_value_append(std::string &out, const ocs::tom::ConstElement<ocs::tom::CE> rep,
                                      uint32_t &dominant, double *dbl_value, uint64_t *uint64_value) {
   DENTER(TOP_LAYER);

   bool ret = true;
   // the value of the job's request when there is one, the value of the resource otherwise
   const bool use_pj = !ocs::uti::has_all(rep.get<CE_pj_dominant>(), DOMINANT_TYPE_VALUE);
   dominant = use_pj ? rep.get<CE_pj_dominant>() : rep.get<CE_dominant>();

   double val = 0;
   switch (static_cast<ocs::CEntry::Type>(rep.get<CE_valtype>())) {
      case ocs::CEntry::Type::HOST:
      case ocs::CEntry::Type::STR:
      case ocs::CEntry::Type::CSTR:
      case ocs::CEntry::Type::RESTR:
         if (const char *s = use_pj ? rep.get<CE_pj_stringval>() : rep.get<CE_stringval>(); s != nullptr) {
            out.append(s);
         } else {
            ret = false;
         }
         break;
      case ocs::CEntry::Type::TIME:
         val = use_pj ? rep.get<CE_pj_doubleval>() : rep.get<CE_doubleval>();
         ocs_double_time_append(out, val);
         break;
      case ocs::CEntry::Type::MEM:
         val = use_pj ? rep.get<CE_pj_doubleval>() : rep.get<CE_doubleval>();
         ocs_double_memory_append(out, val);
         break;
      case ocs::CEntry::Type::INT:
      case ocs::CEntry::Type::RSMAP:
         val = use_pj ? rep.get<CE_pj_doubleval>() : rep.get<CE_doubleval>();
         ocs_double_int_append(out, val);
         break;
      default:
         val = use_pj ? rep.get<CE_pj_doubleval>() : rep.get<CE_doubleval>();
         ocs_double_append(out, val);
         break;
   }
   if (dbl_value != nullptr) {
      *dbl_value = val;
   }
   if (uint64_value != nullptr) {
      // CS-3494: a negative value, e.g. a resource quota limit "slots=-5", was cast to uint64_t undefined
      *uint64_value = ocs_centry_value_to_uint64(val);
   }

   DRETURN(ret);
}


/**
 * @brief The sign of a slot count
 *
 * Booking and unbooking share the same code paths with a positive or negative
 * slot count, so the sign says which of the two is happening.
 *
 * @param slots the slot count
 * @return 1 for a positive count, -1 for a negative one, 0 for zero
 */
int slot_signum(int slots) {
   int ret = 0;

   if (slots > 0) {
      ret = 1;
   } else if (slots < 0) {
      ret = -1;
   }

   return ret;
}

/**
 * Evaluate if booking for a specific consumable shall actually be done.
 *
 * @param[in] consumable type, e.g. CONSUMABLE_NO, CONSUMABLE_YES, ...
 * @param[in] is_master_task is booking done for the master task of a parallel job (or the one task of a sequential job)
 * @param[in] do_per_host_booking shall booking be done for a per-host consumable (true only for the first task on a host)
 * @return true, if booking shall be done, else false
 */
bool consumable_do_booking(uint32_t consumable, bool is_master_task, bool do_per_host_booking) {
   bool ret = true;

   switch (consumable) {
      case CONSUMABLE_NO:
         ret = false;
         break;
      case CONSUMABLE_JOB:
         if (!is_master_task) {
            ret = false;
         }
         break;
      case CONSUMABLE_HOST:
         // if we do not do per_host_booking,
         // or we already did the booking for a per-host variable
         if (!do_per_host_booking) {
            ret = false;
         }
         break;
   }

   return ret;
}

/**
 * Returns the number of slots which shall be debited for.
 * Depends on the consumable type,
 * for CONSUMABLE_YES it is the given number of slots,
 * but for CONSUMABLE_JOB and CONSUMABLE_HOST requests are only booked once (1, or -1 for undebiting)
 *
 * @param[in] consumable type, e.g. CONSUMABLE_NO, CONSUMABLE_YES, ...
 * @param[in] slots the number of slots (tasks) which shall be booked on a resource
 * @return the slot count to debit
 */
int consumable_get_debit_slots(uint32_t consumable, int slots) {
   // default: CONSUMABLE_YES
   int ret = slots;

   if (consumable == CONSUMABLE_JOB || consumable == CONSUMABLE_HOST) {
      // it's a job consumable or a host consumable, we don't multiply with slots
      ret = slot_signum(slots);
   }

   return ret;
}
