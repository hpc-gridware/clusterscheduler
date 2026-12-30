/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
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
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief What every switch family of `qconf` shares, see the header
 */

#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstring>
#include <dirent.h>
#include <format>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

#include "uti/ocs_Tokenizer.h"
#include "uti/sge_io.h"
#include "uti/sge_log.h"
#include "uti/msg_utilib.h"
#include "uti/sge_stdio.h"
#include "uti/sge_string.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_strerror.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "spool/flatfile/sge_flatfile.h"
#include "sge.h"
#include "usage.h"
#include "msg_common.h"
#include "msg_qconf.h"

#include "ocs_qconf_common.h"
#include "ocs_qconf_parse.h"

/* ===== CS-2298: shared helpers for qconf add/modify/delete enhancements =====
 *
 * These are object-agnostic (parameterised by the GDI target, the
 * descriptor, the object's spooling fields and its name attribute), so every
 * per-object branch can reuse the same upsert / directory / file-delete logic.
 */

/* CS-2299 hardening flags, set by the argv pre-scan in sge_parse_qconf().
 * They are global because every shared helper below consults them and the
 * option loop processes switches left-to-right (a flag must take effect
 * regardless of where on the command line it appears). */
bool qconf_opt_dry_run = false;   /* H3 (-dry):    validate/report, do not send */
bool qconf_opt_assume_yes = false; /* H6 (-y):     skip the bulk-delete prompt, overwrite export files */
bool qconf_opt_strict = false;    /* H2 (-strict): apply nothing unless all files valid */
spool_flatfile_format qconf_opt_format = SP_FORM_ASCII;  ///< see the declaration in `ocs_qconf_parse.h`

const char *
qconf_cstr(const char *s) {
   return s != nullptr ? s : "(null)";
}

std::string
qconf_vformat(const char *fmt, va_list ap) {
   va_list measure;
   va_copy(measure, ap);
   const int len = vsnprintf(nullptr, 0, fmt, measure);
   va_end(measure);
   if (len <= 0) {
      return {};
   }
   std::string text(static_cast<size_t>(len), '\0');
   vsnprintf(text.data(), text.size() + 1, fmt, ap);
   return text;
}

std::string
qconf_format(const char *fmt, ...) {
   va_list ap;
   va_start(ap, fmt);
   std::string text = qconf_vformat(fmt, ap);
   va_end(ap);
   return text;
}

void
qconf_msg(std::ostream &os, const char *fmt, ...) {
   va_list ap;
   va_start(ap, fmt);
   os << qconf_vformat(fmt, ap);
   va_end(ap);
}

void
qconf_info(std::ostream &os, const char *fmt, ...) {
   va_list ap;
   va_start(ap, fmt);
   os << qconf_vformat(fmt, ap) << "\n";
   va_end(ap);
}

void
qconf_answer(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const answer_quality_t quality, const char *fmt, ...) {
   va_list ap;
   va_start(ap, fmt);
   const std::string text = qconf_vformat(fmt, ap);
   va_end(ap);
   const uint32_t status = (quality == ANSWER_QUALITY_ERROR || quality == ANSWER_QUALITY_CRITICAL)
                           ? STATUS_EUNKNOWN : STATUS_OK;
   answer_list_add(alpp, text.c_str(), status, quality);
}

int
qconf_answer_take(ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::tom::ListPtr<ocs::tom::AN> *from) {
   int failed = 0;
   bool fatal = false;
   for (const auto aep : from->get()) {
      if (aep.get<AN_quality>() == ANSWER_QUALITY_END) {
         continue;
      }
      if (answer_get_status(aep) != STATUS_OK) {
         failed = 1;
      }
      if (!answer_is_recoverable(aep)) {
         fatal = true;
      }
   }
   if (*from != nullptr) {
      if (*alpp == nullptr) {
         *alpp = ocs::tom::ListPtr<ocs::tom::AN>::create("answers");
      }
      (*alpp)->splice(std::move(*from));
   }
   if (fatal) {
      /* prints up to the answer that cannot be recovered from, and exits there */
      qconf_answer_print(alpp);
   }
   return failed;
}

void
qconf_answer_print(ocs::tom::ListPtr<ocs::tom::AN> *alpp, FILE *info_stream) {
   for (const auto aep : **alpp) {
      const uint32_t quality = aep.get<AN_quality>();
      if (quality == ANSWER_QUALITY_END) {
         continue;
      }
      answer_exit_if_not_recoverable(aep);
      const char *text = aep.get<AN_text>();
      if (text == nullptr) {
         continue;
      }
      switch (quality) {
         case ANSWER_QUALITY_CRITICAL:
            fprintf(stderr, "%s%s\n", MSG_LOG_CRITICALERROR, text);
            break;
         case ANSWER_QUALITY_ERROR:
            fprintf(stderr, "%s%s\n", MSG_LOG_ERROR, text);
            break;
         case ANSWER_QUALITY_WARNING:
            fprintf(stderr, "%s\n", text);
            break;
         default:
            fprintf(info_stream, "%s\n", text);
            break;
      }
   }
   if (alpp != nullptr) {
      alpp->reset();
   }
}

bool
qconf_confirm(const char *prompt, ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   qconf_answer_print(alpp);
   printf("%s", prompt);
   fflush(stdout);
   // the whole line is the answer: a long answer no longer leaves its rest for the next question (CS-3409)
   std::string answer;
   if (!ocs_read_raw_line(stdin, answer)) {
      printf("\n");
      return false;
   }
   return !answer.empty() && (answer.front() == 'y' || answer.front() == 'Y');
}

/**
 * @brief Read and validate a single object from an ASCII flatfile.
 *
 * A @p filename of "-" reads from stdin (CS-2299 H4). On any read or
 * unprocessed-field error the answer list is shown and an empty handle is
 * returned. When @p validate is non-null it is run on the parsed object and a
 * non-STATUS_OK result is treated the same way (so -strict catches semantic
 * errors during the validation pass, before anything is sent).
 *
 * @tparam T the object type
 * @param fields   spooling field list describing the file format
 * @param filename path to read, or "-" for stdin
 * @param validate optional object validator returning STATUS_OK on success, or nullptr
 * @param alpp     the answer list of the operation, receives what the parse reported
 * @param sfi      flatfile spooling instruction (qconf_sfi for most types; complex
 *                 entries use qconf_ce_sfi - CS-2303)
 * @param prepare  optional transform run on the object after the read (e.g.
 *                 resolve a hostname), or nullptr - CS-2304
 * @param parse_values the parse_values flag of spool_flatfile_read_object()
 * @return the parsed object, or an empty handle on error
 */
template <ocs::tom::ObjectType T>
static ocs::tom::ElementPtr<T>
qconf_read_object_file(spooling_field *fields, const char *filename, const ocs_qconf_check_fn<T> validate,
                       ocs::tom::ListPtr<ocs::tom::AN> *alpp, const spool_flatfile_instr *sfi,
                       const ocs_qconf_check_fn<T> prepare, const bool parse_values) {
   DENTER(TOP_LAYER);
   /* The chain itself moved to ocs_qconf_parse_object() in the procedure library,
    * because qmaster needs the same one for a write procedure and two copies
    * would drift. What stays here is the client's half of it: the format comes
    * from this process's -fmt, and the messages are printed rather than carried
    * back to a caller. */
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   auto ep = ocs_qconf_parse_object<T>(&alp, fields, qconf_opt_format, filename, nullptr,
                                       validate, sfi, prepare, parse_values);
   qconf_answer_take(alpp, &alp);
   DRETURN(ep);
}

int
qconf_for_each_file(const char *path, int (*per_file)(const char *, void *), void *ctx,
                    ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   if (!sge_is_directory(path)) {
      return per_file(path, ctx);
   }

   DIR *dir = opendir(path);
   if (dir == nullptr) {
      qconf_answer(alpp, ANSWER_QUALITY_ERROR, MSG_QCONF_CANTOPENDIRECTORY_SS, path, ocs_strerror(errno));
      return 1;
   }
   /* readdir() returns the entries in whatever order the file system keeps them,
    * which differs between file systems and even between two runs on the same
    * one. The names are sorted first, so a directory is always processed - and
    * reported - in the same order (CS-3699). */
   std::vector<std::string> files;
   for (const dirent *de = readdir(dir); de != nullptr; de = readdir(dir)) {
      if (de->d_name[0] == '.') {
         continue;   /* skip ., .. and hidden files */
      }
      std::string fp = std::format("{}/{}", path, de->d_name);
      if (!sge_is_directory(fp.c_str())) {   /* skip nested directories */
         files.emplace_back(std::move(fp));
      }
   }
   closedir(dir);
   /* byte order of the names, independent of the locale */
   std::ranges::sort(files);

   int failures = 0;
   for (const auto &fp : files) {
      failures += per_file(fp.c_str(), ctx);
   }
   return failures;
}

int
qconf_collect_name(const char *filepath, void *vctx) {
   DENTER(TOP_LAYER);
   auto *ctx = static_cast<qconf_file_ctx *>(vctx);
   const int failed = ocs_with_qconf_object(ctx->object, [ctx, filepath](const auto &entry) {
      using E = ocs_qconf_object_entry_t<decltype(entry)>;
      /* deletion only needs the name, so no object validator is applied here */
      auto ep = qconf_read_object_file<typename E::type>(ctx->fields, filepath, nullptr, ctx->alpp,
                                                         entry.desc.sfi, entry.hooks.prepare, ctx->parse_values);
      if (ep == nullptr) {
         ctx->n_fail++;
         return 1;
      }
      const char *name = ocs_qconf_key_of<E>(*ep);
      if (name != nullptr) {
         /* CS-2299 H5: deleting is idempotent - whether the object still exists is
          * qmaster's to decide, under the lock, which skips it with a warning
          * naming this file (CS-2983) */
         ctx->names->emplace_back(name);
         ctx->sources->emplace_back(filepath);
         ctx->n_ok++;
      }
      return 0;
   });
   DRETURN(failed);
}

/** @brief Read a stream to its end into a string
 * @param fp the stream to read
 * @param text receives the content, cleared first
 * @return true when the stream was read without error
 */
static bool
qconf_read_stream_text(FILE *fp, std::string &text) {
   text.clear();
   char chunk[4096];
   size_t n;
   while ((n = fread(chunk, 1, sizeof(chunk), fp)) > 0) {
      text.append(chunk, n);
   }
   return ferror(fp) == 0;
}

int
qconf_collect_text(const char *filepath, void *vctx) {
   auto *ctx = static_cast<qconf_text_ctx *>(vctx);

   std::string text;
   // CS-2299 H4: "-" reads the object from stdin
   const bool ok = (strcmp(filepath, "-") == 0) ? qconf_read_stream_text(stdin, text)
                                                : qconf_read_file_text(filepath, text);
   if (!ok) {
      qconf_answer(ctx->alpp, ANSWER_QUALITY_ERROR, MSG_ERROROPENINGFILEFORREADING_SS, filepath, ocs_strerror(errno));
      ctx->n_fail++;
      return 1;
   }

   ctx->items->push_back({filepath, std::move(text)});
   return 0;
}

bool
qconf_read_file_text(const char *filename, std::string &text) {
   DENTER(TOP_LAYER);

   FILE *fp = fopen(filename, "r");
   if (fp == nullptr) {
      DRETURN(false);
   }
   const bool ok = qconf_read_stream_text(fp, text);
   fclose(fp);

   DRETURN(ok);
}

/* ===== CS-2311: cluster/host configuration helpers ========================
 * The config object keys on the host name, which is the file *basename* (not a
 * field inside the file), and -Aconf/-Mconf already accept a comma-separated
 * file list. So config gets its own file/dir helpers (like RQS) rather than the
 * field-name-based qconf_delete_path. What is left of them is
 * the path handling: since CS-2823 the writing itself is the procedure's, and
 * the basename travels with the request as the object's name, because a
 * configuration's text does not carry it. Deleting is the delete action's
 * (CS-2983). */

const char *
qconf_conf_host_of(const char *filepath, const ocs::tom::Element<ocs::tom::EH> host_ep) {
   DENTER(TOP_LAYER);

   const char *slash = strrchr(filepath, '/');
   const char *base = slash != nullptr ? slash + 1 : filepath;
   host_ep.set<EH_name>(ocs::tom::Host(base));
   ocs_resolve_host<EH_name>(host_ep);   /* best-effort, like -Aconf/-dconf */
   const char *hostname = host_ep.get<EH_name>();

   DRETURN(hostname);
}

bool
qconf_missing_argument(const qconf_op &op, ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   if (op.spec == nullptr || op.args.size() >= static_cast<size_t>(op.spec->min_args)) {
      return false;
   }
   qconf_answer(alpp, ANSWER_QUALITY_ERROR, MSG_QCONF_NOOPTIONARGPROVIDEDTOX_S,
                op.args.empty() ? op.token.c_str() : op.args.back().c_str());
   return true;
}

/** @brief Resolve one host name the way the exec host switches always did
 * @param name the name as typed
 * @param resolved receives the resolved name
 * @param alpp the answer list of the operation, receives the message
 * @return true when it resolved; false after the message
 */
static bool
qconf_resolve_one_host(const char *name, std::string &resolved, ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   auto host_ep = ocs::tom::ElementPtr<ocs::tom::EH>::create();
   host_ep->set<EH_name>(ocs::tom::Host(name));
   const bool ok = (ocs_resolve_host<EH_name>(*host_ep) == CL_RETVAL_OK);
   if (ok) {
      resolved = host_ep->get<EH_name>();
   } else {
      qconf_answer(alpp, ANSWER_QUALITY_ERROR, MSG_SGETEXT_CANTRESOLVEHOST_S, host_ep->get<EH_name>().c_str());
   }
   return ok;
}

void
qconf_names_ae(const qconf_op &op, std::vector<std::string> &names, bool &failed,
               ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   if (op.args.empty()) {
      names.emplace_back(SGE_TEMPLATE_NAME);
      return;
   }
   std::string resolved;
   if (qconf_resolve_one_host(op.args[0].c_str(), resolved, alpp)) {
      names.push_back(resolved);
   } else {
      failed = true;
   }
}

void
qconf_names_one_host(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                     ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   std::string resolved;
   if (qconf_resolve_one_host(op.args[0].c_str(), resolved, alpp)) {
      names.push_back(resolved);
   } else {
      failed = true;
   }
}

void
qconf_names_host_list(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                      ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   DENTER(TOP_LAYER);

   std::string arg = op.args[0];
   const auto hosts = parse_name_list_to_list<EH_name>("hosts to change", arg.data());
   for (const auto host_ep : *hosts) {
      if (ocs_resolve_host<EH_name>(host_ep) != CL_RETVAL_OK) {
         qconf_answer(alpp, ANSWER_QUALITY_ERROR, MSG_SGETEXT_CANTRESOLVEHOST_S,
                      host_ep.get<EH_name>().c_str());
         failed = true;
         continue;
      }
      names.emplace_back(host_ep.get<EH_name>().c_str());
   }

   DRETURN_VOID;
}

void
qconf_names_userset_list(const qconf_op &op, std::vector<std::string> &names, [[maybe_unused]] bool &failed,
                         [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   DENTER(TOP_LAYER);

   std::string arg = op.args[0];
   const auto usersets = parse_name_list_to_list<US_name>("usersets", arg.data());
   for (const auto us_ep : *usersets) {
      const char *name = us_ep.get<US_name>();
      names.emplace_back(name != nullptr ? name : "");
   }

   DRETURN_VOID;
}

void
qconf_names_user_list(const qconf_op &op, std::vector<std::string> &names, [[maybe_unused]] bool &failed,
                      [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   DENTER(TOP_LAYER);

   const auto users = ocs::tom::ListPtr<ocs::tom::ST>::from_string<ST_name>(op.args[0].c_str(), ", ");
   for (const auto user_ep : *users) {
      names.emplace_back(user_ep.get<ST_name>());
   }

   DRETURN_VOID;
}

/** @brief The host list of the configuration switches, each host resolved (CS-2967)
 *
 * "host1,host2,..." split at the commas (a run of commas counts as one),
 * "global" when no list is given, and the alias "global" in any case
 * spelled as the global configuration's name. A host that does not resolve is
 * reported with the reason; it is left out unless @p keep_unresolved, which is
 * what "-mconf" always did - it edits the configuration under the name as typed.
 *
 * @param op the operation
 * @param names receives the configuration names
 * @param failed set when a host was left out
 * @param alpp the answer list of the operation, receives the reason a host did not resolve
 * @param keep_unresolved serve a host that does not resolve under its name as typed
 */
static void
qconf_names_conf_hosts(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                       ocs::tom::ListPtr<ocs::tom::AN> *alpp, const bool keep_unresolved) {
   const std::string list = op.args.empty() ? SGE_GLOBAL_NAME : op.args[0];
   auto host_ep = ocs::tom::ElementPtr<ocs::tom::EH>::create();
   ocs::uti::Tokenizer tok{list, ","};
   while (const auto name = tok.next_string()) {
      const char *cp = name->c_str();
      host_ep->set<EH_name>(ocs::tom::Host(cp));
      const int ret = ocs_resolve_host<EH_name>(*host_ep);
      if (ret != CL_RETVAL_OK) {
         qconf_answer(alpp, ANSWER_QUALITY_ERROR, MSG_SGETEXT_CANTRESOLVEHOST_SS, cp, ocs::comm::error_text(ret));
         if (!keep_unresolved) {
            failed = true;
            continue;
         }
      }
      const char *hostname = host_ep->get<EH_name>();
      names.emplace_back((strcasecmp(hostname, SGE_GLOBAL_NAME) == 0) ? SGE_GLOBAL_NAME : hostname);
   }
}

void
qconf_names_conf_strict(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                        ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   qconf_names_conf_hosts(op, names, failed, alpp, false);
}

void
qconf_names_conf_lenient(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                         ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   qconf_names_conf_hosts(op, names, failed, alpp, true);
}

void
qconf_names_conf_paths(const qconf_op &op, std::vector<std::string> &names, [[maybe_unused]] bool &failed,
                       [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   const std::string list = op.args.empty() ? SGE_GLOBAL_NAME : op.args[0];
   for (const std::string_view name : ocs::uti::Tokens(list, ",")) {
      names.emplace_back(name);
   }
}
