#pragma once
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
 * @brief What every switch family of `qconf` shares (CS-2972)
 *
 * The hardening options, the message helpers, the file iteration, the
 * name hooks that turn the argument of a
 * switch into object names, and the result every dispatcher reports.
 */

#include <algorithm>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <ostream>
#include <string>
#include <vector>

#include "tom/ocs_Types.h"
#include "gdi/ocs_gdi_Target.h"
#include "sgeobj/sge_answer.h"
#include "spool/sge_spooling_utilities.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "tom/ocs_Element.h"
#include "procedure/qconf/ocs_QConfObject.h"
#include "procedure/qconf/ocs_QConfParameter.h"
#include "procedure/qconf/write/ocs_QConfWriteParameter.h"

/** @brief H3 (-dry):    validate/report, do not send */
extern bool qconf_opt_dry_run;

/** @brief H6 (-f):      skip the bulk-delete prompt */
extern bool qconf_opt_force;

/** @brief H2 (-strict): apply nothing unless all files valid */
extern bool qconf_opt_strict;

/**
 * @brief Print a message-catalogue line (plus newline) to a stream.
 *
 * Used for the always-visible informational output (batch summaries, dry-run
 * previews). These are not errors or warnings, and LOG_INFO is suppressed at the
 * default client log level, so they go to the output stream like qconf's other
 * normal output.
 *
 * @param os  the stream to write to
 * @param fmt a MSG_* catalogue (printf-style) format string
 * @param ... arguments for @p fmt
 */
void
qconf_info(std::ostream &os, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/**
 * @brief Ask the user to confirm a prompt on the terminal (CS-2299 H6).
 *
 * The messages the operation has collected so far are printed first, so that
 * what the question is about stands above it (CS-2971).
 *
 * The answer is the whole line read with ocs_read_raw_line() (CS-3409); before, only its first 15 characters
 * were read and the rest was left in stdin for the next question.
 *
 * @param prompt a MSG_* line to print, including its own "(y/n)" suffix
 * @param alpp   the answer list of the operation
 * @return true on an explicit yes; false on no, EOF or a non-tty stdin
 *
 * @note Deliberately still on stdout/stdin rather than on the output stream
 *       (CS-1841): a prompt and its answer belong to a terminal, and there is
 *       nothing to ask once this runs inside qmaster.
 */
bool
qconf_confirm(const char *prompt, ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/**
 * @brief Apply a callback to a file, or to every file in a directory (CS-2298 C3/C5).
 *
 * When @p path is a regular file, @p per_file is invoked once for it. When it is
 * a directory, @p per_file is invoked for every non-hidden regular file inside
 * it (nested directories are skipped), in the byte order of the file names, so
 * the same directory is always processed in the same order (CS-3699).
 *
 * @param path     file or directory to process
 * @param per_file callback invoked as per_file(filepath, ctx), returning a failure count
 * @param ctx      opaque context passed through to @p per_file
 * @param alpp     the answer list of the operation, for a directory that cannot be opened
 * @return the total number of failures (an opendir error counts as one)
 */
int
qconf_for_each_file(const char *path, int (*per_file)(const char *, void *), void *ctx,
                    ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/** @brief The most objects one request of a bulk add, modify or delete carries (CS-3518)
 *
 * qmaster handles one request as one unit of work under the global write lock:
 * every object of it is verified, stored, spooled and announced before any other
 * write request - a scheduler order, an execd report, a submit - is served. A
 * directory of 20000 objects in one request held the lock for minutes and ran
 * into the client's receive timeout. So qconf sends a bulk operation in requests
 * of at most this many objects, one after another, and qmaster releases the lock
 * between them.
 *
 * Fixed rather than configurable: at a few milliseconds per object a chunk keeps
 * the lock for seconds at most, and the number of requests it adds is small
 * against the number of objects.
 */
inline constexpr std::size_t OCS_QCONF_BULK_CHUNK_SIZE = 1000;

/** @brief Split a bulk operation into the chunks it is sent in (CS-3518)
 *
 * Calls @p per_chunk for consecutive ranges [begin, end) of at most
 * OCS_QCONF_BULK_CHUNK_SIZE elements that together cover [0, count), in order.
 * The chunks keep the order of the elements: qmaster applies the objects of a
 * request in the order given, and an object still finds every object before it,
 * whether that one went in with an earlier request or with its own. That order
 * is the order of the command line, or for a directory the sorted order of its
 * file names (qconf_for_each_file()). It is reproducible, but it is no
 * dependency order across types: a cluster queue naming a new host group whose
 * file comes later is refused unless the group exists already. Within the types
 * referring to their own type qmaster orders a write itself, see below.
 *
 * Host groups, cluster queues and roles are not split at all (CS-3700): they
 * refer to objects of their own type, and only qmaster knows the references of
 * the objects it holds, so only qmaster can put such a set into an order that
 * works - and only within one request. It does so for writes (CS-3701); for
 * deletes (CS-3702) one request so far only keeps the set free of other
 * requests between its objects. See object_type_refers_to_own_type().
 * The callers send them in one request whatever their number.
 *
 * Every chunk is sent, whatever an earlier one reported: a bulk operation was
 * never atomic, and a failing object stops neither its own request nor the next.
 *
 * @tparam F callable as per_chunk(size_t begin, size_t end)
 * @param count the number of elements of the bulk operation
 * @param per_chunk called once per chunk with its first and one past its last index
 * @return the number of chunks, 0 for a count of 0
 */
template <typename F>
std::size_t
ocs_qconf_for_each_chunk(const std::size_t count, F &&per_chunk) {
   std::size_t chunks = 0;
   for (std::size_t begin = 0; begin < count; begin += OCS_QCONF_BULK_CHUNK_SIZE) {
      per_chunk(begin, std::min(count, begin + OCS_QCONF_BULK_CHUNK_SIZE));
      chunks++;
   }
   return chunks;
}

/** @brief Context shared by the per-file callbacks driven by qconf_for_each_file(). */
struct qconf_file_ctx {
   std::ostream *os;               ///< where the per-file messages go (CS-1841)
   QConfObj object;                ///< the object type, which the read is dispatched on (CS-2795)
   spooling_field *fields;    ///< spooling field list, resolved from the descriptor's provider
   bool parse_values;         ///< spool_flatfile_read_object parse_values flag; the delete path
                              ///< takes it from the descriptor, the apply path always parses
   std::vector<std::string> *names;   ///< the collected names
   std::vector<std::string> *sources; ///< for each name the file it was read from (CS-2983)
   int n_ok;                  ///< names collected (CS-2299 H1)
   int n_fail;                ///< files that failed (CS-2299 H1)
   ocs::tom::ListPtr<ocs::tom::AN> *alpp;              ///< the answer list of the operation (CS-2971)
};

/**
 * @brief Per-file callback: read one object and queue its name for deletion (CS-2298 C5).
 *
 * The name and the file are queued whether or not such an object exists: since
 * CS-2983 qmaster skips a name that no longer exists, under the lock. Updates
 * the n_ok / n_fail counters in the context.
 *
 * @param filepath path of the object file to read
 * @param vctx     pointer to the qconf_file_ctx for this batch
 * @return 0 on success, 1 on read failure
 */
int
qconf_collect_name(const char *filepath, void *vctx);

/** @brief One object text of a write, as read from its file (CS-3518)
 *
 * Collected for the whole path first and put into requests afterwards, so that a
 * bulk write can be sent in chunks, see ocs_qconf_for_each_chunk().
 */
struct OcsQConfWriteItem {
   std::string label;   ///< what the answer calls the item: the file it was read from
   std::string text;    ///< the object text, unparsed
};

/** @brief Context of the batch being assembled for the write procedure (CS-2822). */
struct qconf_text_ctx {
   std::vector<OcsQConfWriteItem> *items;   ///< the texts read so far, in the order of the files
   int n_fail;                             ///< files this side could not read at all
   ocs::tom::ListPtr<ocs::tom::AN> *alpp;  ///< the answer list of the operation (CS-2971)
};

/** @brief qconf_for_each_file() callback: hand one file's text to the batch
 *
 * The file is not parsed here. That is the whole point of the write procedure:
 * only qmaster knows what it masked when it rendered the object, so only qmaster
 * may read the text back - see ocs::QConfWriteParameter.
 *
 * What is still this side's business is the file itself, and a file that cannot
 * be opened is reported with the same message the flat file reader used to
 * report it with, because that is what the user has always seen.
 *
 * @param filepath the file to read, `-` for stdin
 * @param vctx the batch being filled
 * @return 0 when the text was added, 1 when the file could not be read
 */
int
qconf_collect_text(const char *filepath, void *vctx);

/** @brief Read a whole file into a string
 * @param filename the file to read
 * @param text receives the content, cleared first
 * @return true when the file was read without error
 */
bool qconf_read_file_text(const char *filename, std::string &text);

/** @brief Resolve the host key of a configuration file
 *
 * The files of "-Aconf"/"-Mconf"/"-Dconf" are named after their hosts, so the
 * basename is the host, resolved in place.
 *
 * @param filepath the configuration file
 * @param host_ep receives the resolved host in EH_name
 * @return the resolved host name, owned by @p host_ep
 */
const char *
qconf_conf_host_of(const char *filepath, ocs::tom::Element<ocs::tom::EH> host_ep);

/** @brief Context for the config apply per-file callback. */
struct qconf_conf_ctx {
   std::ostream *os;   ///< where the per-file messages go (CS-1841)
   int n_ok;         ///< files applied (CS-2299 H1)
   int n_fail;       ///< files that failed
   ocs::tom::ListPtr<ocs::tom::AN> *alpp;     ///< the answer list of the operation (CS-2971)
};

/** @brief Report an operation whose command line ended before its mandatory arguments (CS-2969)
 *
 * The parser hands such an operation over truncated on purpose
 * (QConfParseStatus::MISSING_ARGUMENT), so that whoever serves it reports it in
 * the switch's own words. The option blocks did that by running into the end of
 * their slice in sge_parser_get_next(); the table dispatchers have no slice to
 * walk, so they ask here, and report what sge_parser_get_next() reported - the
 * last word that was given; the caller asks for the usage with
 * QConfOpResult::FAILED_USAGE.
 *
 * @param op   the operation a table is about to serve
 * @param alpp the answer list of the operation, receives the message
 * @return true when an argument is missing and the operation has been reported
 */
bool
qconf_missing_argument(const qconf_op &op, ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/** @brief What one of the table driven dispatchers made of an operation
 *
 * One answer instead of two signals: before CS-2950 a dispatcher returned
 * whether it had handled the operation and raised a separate exit status for
 * whether that had failed, so that the loop could go on after a failure. Since
 * a failure stops the command line, "handled" and "failed" are simply two of
 * the three outcomes.
 */
enum class QConfOpResult {
   NOT_HANDLED,  ///< not a switch of this dispatcher; the next one or a block serves it
   OK,           ///< served, and it succeeded
   FAILED,       ///< served, and it failed; the command line stops
   FAILED_USAGE  ///< as FAILED, and the usage is printed after the messages (CS-2971)
};

/** @brief Format a printf-style text into a string
 *
 * The message catalogue (`MSG_*`) is printf shaped and only known at run time,
 * so its texts cannot go through `std::format`; this is the one place they are
 * formatted (CS-2972).
 *
 * @param fmt a printf-style format, usually a MSG_* catalogue entry
 * @param ap  arguments for @p fmt
 * @return the formatted text
 */
std::string
qconf_vformat(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));

/** @brief Format a printf-style text into a string, see qconf_vformat()
 * @param fmt a printf-style format, usually a MSG_* catalogue entry
 * @param ... arguments for @p fmt
 * @return the formatted text
 */
std::string
qconf_format(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/** @brief Add a message of the client's own to the answer list of an operation (CS-2971)
 *
 * What the client has to say goes the way of what qmaster says: into the answer
 * list of the operation, which qconf_answer_print() prints when the operation is
 * done. An error carries a failing status, anything else STATUS_OK.
 *
 * @param alpp    the answer list of the operation
 * @param quality ANSWER_QUALITY_ERROR, _WARNING or _INFO
 * @param fmt     a printf-style format, usually a MSG_* catalogue entry
 * @param ...     arguments for @p fmt
 */
void
qconf_answer(ocs::tom::ListPtr<ocs::tom::AN> *alpp, answer_quality_t quality, const char *fmt,
             ...) __attribute__((format(printf, 3, 4)));

/** @brief Move an answer list qmaster sent into the answer list of an operation (CS-2971)
 *
 * An answer the client cannot recover from - no qmaster, no commd - ends the
 * client at once, as answer_exit_if_not_recoverable() always did: the list is
 * printed up to that answer, then the process exits.
 *
 * @param alpp the answer list of the operation
 * @param from the list to move; freed and set to nullptr
 * @return 1 when one of the moved answers has a failing status, 0 otherwise
 */
int
qconf_answer_take(ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::tom::ListPtr<ocs::tom::AN> *from);

/** @brief Print the answer list of an operation, the one way qconf reports (CS-2971)
 *
 * An error is printed with the "error: " prefix (a critical one with
 * "critical error: "), a warning or an information as it is. Errors and
 * warnings go to stderr, informations to @p info_stream.
 *
 * @param alpp        the answer list; freed and set to nullptr
 * @param info_stream where an information goes
 */
void
qconf_answer_print(ocs::tom::ListPtr<ocs::tom::AN> *alpp, FILE *info_stream = stderr);

/** @brief Turn the argument of a switch into the names it is served for, one call each (CS-2967)
 *
 * The hook column of qconf_write_table and qconf_sub_procedure_table. A row
 * without one is served once, with its argument as typed; a row with one is
 * served once per name the hook returns. A name the hook cannot use it reports
 * itself and leaves out, setting @p failed, so the others are still served -
 * which is what the blocks did.
 *
 * @param op the operation
 * @param names receives the names to serve
 * @param failed set when a name had to be left out
 * @param alpp the answer list of the operation, receives the reason a name was left out
 */
using qconf_names_hook = void (*)(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                                  ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/** @brief "-ae [host]": the template when no name is given, the resolved host otherwise
 *
 * The template is an entry in the exec host list and not a host, so it is the
 * one name that must not be resolved.
 *
 * @param op the operation
 * @param names receives the name to edit
 * @param failed set when the host does not resolve
 * @param alpp the answer list of the operation
 */
void
qconf_names_ae(const qconf_op &op, std::vector<std::string> &names, bool &failed,
               ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/** @brief "-se host": the one host, resolved
 * @param op the operation
 * @param names receives the name to show
 * @param failed set when the host does not resolve
 * @param alpp the answer list of the operation
 */
void
qconf_names_one_host(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                     ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/** @brief "-me host,...": every host of the list, each resolved; one that does not is left out
 * @param op the operation
 * @param names receives the names to edit
 * @param failed set when a host does not resolve
 * @param alpp the answer list of the operation
 * @return none
 */
void
qconf_names_host_list(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                      ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/** @brief "-mu userset,...": every userset of the list
 *
 * One round trip per name, as edit_usersets() had it; a name that is no
 * userset yet is answered by the read with the template and created on exit.
 *
 * @param op the operation
 * @param names receives the names to edit
 * @param failed unused, every name is served
 * @param alpp the answer list of the operation
 * @return none
 */
void
qconf_names_userset_list(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                         ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/** @brief "-suser user,...": every user of the list
 * @param op the operation
 * @param names receives the names to show
 * @param failed unused, every name is served
 * @param alpp the answer list of the operation
 * @return none
 */
void
qconf_names_user_list(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                      ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/** @brief "-sconf"/"-aconf": the host list, a host that does not resolve left out
 * @param op the operation
 * @param names receives the configuration names
 * @param failed set when a host was left out
 * @param alpp the answer list of the operation
 */
void
qconf_names_conf_strict(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                        ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/** @brief "-mconf": the host list, a host that does not resolve kept under its name as typed
 * @param op the operation
 * @param names receives the configuration names
 * @param failed unused, every host is served
 * @param alpp the answer list of the operation
 */
void
qconf_names_conf_lenient(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                         ocs::tom::ListPtr<ocs::tom::AN> *alpp);

/** @brief "-Aconf"/"-Mconf": the file or directory list, "global" when none is given
 *
 * The files are named after the hosts, so a missing list means the file of the
 * global configuration, as it always did.
 *
 * @param op the operation
 * @param names receives the paths
 * @param failed unused
 * @param alpp the answer list of the operation
 */
void
qconf_names_conf_paths(const qconf_op &op, std::vector<std::string> &names, bool &failed,
                       ocs::tom::ListPtr<ocs::tom::AN> *alpp);
