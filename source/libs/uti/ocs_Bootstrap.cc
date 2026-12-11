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
 * @brief Reads the cell's `bootstrap` file into @ref ocs::Bootstrap
 *
 * The setters and the file parser are private and run exactly once, on the
 * first getter call. Everything public in here is a getter that returns a
 * value already read from the file.
 */

#include <algorithm>
#include <atomic>
#include <cassert>
#include <bitset>
#include <cerrno>
#include <climits>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include <array>

#include "uti/ocs_Bootstrap.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_bootstrap_files.h"
#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_nprocs.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_spool.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/msg_utilib.h"
#include "uti/ocs_parse_number.h"

#include "sge.h"

static std::once_flag bootstrap_once;
static std::atomic<bool> bootstrap_initialized{false};

std::optional<std::string> *ocs::Bootstrap::admin_user = nullptr;
std::optional<std::string> *ocs::Bootstrap::default_domain = nullptr;
bool ocs::Bootstrap::has_default_domain_set = false;
std::optional<std::string> *ocs::Bootstrap::spooling_method = nullptr;
std::optional<std::string> *ocs::Bootstrap::spooling_lib = nullptr;
std::optional<std::string> *ocs::Bootstrap::spooling_params = nullptr;
std::optional<std::string> *ocs::Bootstrap::binary_path = nullptr;
std::optional<std::string> *ocs::Bootstrap::qmaster_spool_dir = nullptr;
std::bitset<ocs::Bootstrap::BS_SEC_MODE_NUM_ENTRIES> ocs::Bootstrap::security_modes = std::bitset<BS_SEC_MODE_NUM_ENTRIES>(false);
int ocs::Bootstrap::certificate_lifetime = 365 * 24 * 60 * 60;
int ocs::Bootstrap::certificate_start_offset = -10;
int ocs::Bootstrap::listener_thread_count = 0;
int ocs::Bootstrap::worker_thread_count = 0;
int ocs::Bootstrap::reader_thread_count = 0;
bool ocs::Bootstrap::reader_thread_count_auto = false;
int ocs::Bootstrap::scheduler_thread_count = 0;
bool ocs::Bootstrap::ignore_fqdn = false;
std::optional<std::string> *ocs::Bootstrap::address_from_hostname = nullptr;
bool ocs::Bootstrap::trust_client_hostname = false;
int ocs::Bootstrap::host_cache_life_time = 0;
int ocs::Bootstrap::host_cache_update_time = 0;
int ocs::Bootstrap::host_cache_reresolve_time = 0;

/**
 * @brief Set one of the string entries, creating its never destroyed storage on first use
 *
 * @param store the entry's storage, made with ocs::uti::create() when it is still nullptr
 * @param value the new value, nullptr for not set
 */
static void
set_string_entry(std::optional<std::string> *&store, const char *value) {
   if (store == nullptr) {
      store = ocs::uti::create<std::optional<std::string>>();
   }
   if (value != nullptr) {
      *store = value;
   } else {
      store->reset();
   }
}

/**
 * @brief The value of one of the string entries as a C string
 *
 * @param store the entry's storage, nullptr when it was never set
 * @return the value, or nullptr if it is not set
 */
static const char *
get_string_entry(const std::optional<std::string> *store) {
   return store != nullptr && store->has_value() ? (*store)->c_str() : nullptr;
}

const char*
ocs::Bootstrap::get_name_for_sec_mode(bs_sec_mode_t mode) noexcept {
   auto idx = static_cast<std::size_t>(mode);

   if (idx < BS_SEC_MODE_NUM_ENTRIES) {
      return sec_mode_names[idx];
   }

   return "unknown";
}

/** @brief Set the `admin_user` entry
 *
 * @param new_admin_user the value, which is copied; nullptr for not set
 */
void
ocs::Bootstrap::set_admin_user(const char *new_admin_user) {
   set_string_entry(admin_user, new_admin_user);
}

/** @brief Set the domain appended to a dot-free host name
 *
 * @param new_default_domain_new the domain, or `"none"` for no default domain
 *
 * @note Called once, when the bootstrap file is parsed, and the matching cache
 *       of CS-2680 relies on that: a host group member written as `host:gpu*` is
 *       normalised against this rule when it is written, and a host admitted on
 *       the strength of it is then remembered by name. Should this ever become
 *       changeable at run time, that change **must** invalidate the matching
 *       cache of every host group - otherwise it keeps conferring on the basis
 *       of a name handling that no longer applies.
 */
void
ocs::Bootstrap::set_default_domain(const char *new_default_domain_new) {
   set_string_entry(default_domain, new_default_domain_new);
   const char *domain = get_string_entry(default_domain);
   has_default_domain_set = domain != nullptr && SGE_STRCASECMP(domain, NONE_STR) != 0;
}

/** @brief Set whether host names are compared without their domain part
 *
 * @param new_ignore_fqdn true to cut the domain part off every host name
 *
 * @note Called once, when the bootstrap file is parsed; see the note on
 *       #set_default_domain for what a run-time change would have to invalidate.
 */
void
ocs::Bootstrap::set_ignore_fqdn(const bool new_ignore_fqdn) {
   ignore_fqdn = new_ignore_fqdn;
}

/** @brief Set the `spooling_method` entry
 *
 * @param new_spooling_method the value, which is copied; nullptr for not set
 */
void
ocs::Bootstrap::set_spooling_method(const char *new_spooling_method) {
   set_string_entry(spooling_method, new_spooling_method);
}

/** @brief Set the `spooling_params` entry
 *
 * @param new_spooling_params the value, which is copied; nullptr for not set
 */
void
ocs::Bootstrap::set_spooling_params(const char *new_spooling_params) {
   set_string_entry(spooling_params, new_spooling_params);
}

/** @brief Set the `spooling_lib` entry
 *
 * @param new_spooling_lib the value, which is copied; nullptr for not set
 */
void
ocs::Bootstrap::set_spooling_lib(const char *new_spooling_lib) {
   set_string_entry(spooling_lib, new_spooling_lib);
}

/** @brief Set the `binary_path` entry
 *
 * @param new_binary_path the value, which is copied; nullptr for not set
 */
void
ocs::Bootstrap::set_binary_path(const char *new_binary_path) {
   set_string_entry(binary_path, new_binary_path);
}

/** @brief Set the `qmaster_spool_dir` entry
 *
 * @param new_qmaster_spool_dir the value, which is copied; nullptr for not set
 */
void
ocs::Bootstrap::set_qmaster_spool_dir(const char *new_qmaster_spool_dir) {
   set_string_entry(qmaster_spool_dir, new_qmaster_spool_dir);
}

/** @brief Set the security modes from the `security_mode` entry
 *
 * The entry is a comma separated list of `tls`, `munge` or `none`. The removed modes `afs` (CS-3326), `csp`,
 * `dce` and `kerberos` (CS-2790) and any unknown mode end the process: a cluster that comes up without the
 * security the administrator asked for is worse than one that does not come up.
 *
 * @param new_security_mode the value of the entry
 */
void
ocs::Bootstrap::set_security_mode(const char *new_security_mode) {
   DENTER(TOP_LAYER);

   std::string mode_buffer;
   for (const std::string_view token : ocs::uti::Tokens(new_security_mode, ",")) {
      mode_buffer.assign(token);
      const char *const mode = mode_buffer.c_str();
      if (strcmp(mode, "tls") == 0) {
         security_modes[BS_SEC_MODE_TLS] = true;
      } else if (strcmp(mode, "munge") == 0) {
         security_modes[BS_SEC_MODE_MUNGE] = true;
      } else if (strcmp(mode, "afs") == 0 || strcmp(mode, "csp") == 0 || strcmp(mode, "dce") == 0 ||
                 strcmp(mode, "kerberos") == 0) {
         // These modes were removed. Refusing to start is deliberate: the
         // administrator asked for a security mode, so coming up without one
         // would be worse than not coming up at all.
         CRITICAL(MSG_UTI_SECURITYMODEREMOVED_S, mode);
         sge_exit(1);
      } else if (strcasecmp(mode, NONE_STR) == 0) {
         // "none" is a special case, it means that no security mode is enabled, so we just ignore it
         ;
      } else {
         // A typo here means the administrator believes the cluster is secured
         // when it is not, so this is fatal as well.
         CRITICAL(MSG_UTI_UNKNOWNSECURITYMODE_S, mode);
         sge_exit(1);
      }
   }

   DRETURN_VOID;
}

#define MIN_CERTIFICATE_LIFETIME (120)                ///< shortest accepted certificate lifetime, in seconds
#define MAX_CERTIFICATE_LIFETIME (365 * 24 * 60 * 60) ///< longest accepted certificate lifetime, in seconds (one year)
#define MIN_CERTIFICATE_START_OFFSET (-300)           ///< earliest accepted certificate start, in seconds before now
#define DEFAULT_CERTIFICATE_START_OFFSET (-10)        ///< certificate start used when none is configured
#define MAX_CERTIFICATE_START_OFFSET (0)              ///< latest accepted certificate start: never in the future

/** @brief Set the security parameters from the `security_params` entry
 *
 * The entry is a comma separated list of `certificate_lifetime=<seconds>` and
 * `certificate_start_offset=<seconds>`; a value out of range is clamped, an unknown parameter and a value that
 * is no number (strict since CS-3438) are ignored.
 *
 * @param new_security_params the value of the entry, may be nullptr
 */
void
ocs::Bootstrap::set_security_params(const char *new_security_params) {
   DENTER(TOP_LAYER);

   std::string param_buffer;
   for (const std::string_view token : ocs::uti::Tokens(new_security_params, ",")) {
      param_buffer.assign(token);
      const char *const param = param_buffer.c_str();
      if (strncasecmp(param, "certificate_lifetime=", strlen("certificate_lifetime=")) == 0) {
         const char *str_value = std::strchr(param, '=');
         // strict (CS-3438): a value that is no number is ignored like an unknown parameter, atoi() made it 0
         if (int value = 0; str_value != nullptr && !ocs::uti::parse_number(str_value + 1, value)) {
            DPRINTF("invalid security parameter %s\n", param);
         } else if (str_value != nullptr) {
            if (value < MIN_CERTIFICATE_LIFETIME) {
               value = MIN_CERTIFICATE_LIFETIME;
            }
            if (value > MAX_CERTIFICATE_LIFETIME) {
               value = MAX_CERTIFICATE_LIFETIME;
            }
            certificate_lifetime = value;
         }
      } else if (strncasecmp(param, "certificate_start_offset=", strlen("certificate_start_offset=")) == 0) {
         const char *str_value = std::strchr(param, '=');
         // strict (CS-3438): a value that is no number is ignored like an unknown parameter, atoi() made it 0
         if (int value = 0; str_value != nullptr && !ocs::uti::parse_number(str_value + 1, value)) {
            DPRINTF("invalid security parameter %s\n", param);
         } else if (str_value != nullptr) {
            if (value < MIN_CERTIFICATE_START_OFFSET) {
               value = MIN_CERTIFICATE_START_OFFSET;
            }
            if (value > MAX_CERTIFICATE_START_OFFSET) {
               value = MAX_CERTIFICATE_START_OFFSET;
            }
            certificate_start_offset = value;
         }
      } else {
         DPRINTF("invalid security parameter %s\n", param);
      }
   }

   DRETURN_VOID;
}

/**
 * Matches one comma separated parameter against a "<key>=" prefix and hands back
 * the value belonging to it.
 *
 * The key is written once and its length is known at compile time. A match also
 * settles where the value starts: the prefix ends in the separator, so what follows
 * it is the value and no second search is needed.
 */
static bool
param_matches(const char *param, const std::string_view key, const char **value) {
   if (strncasecmp(param, key.data(), key.size()) != 0) {
      return false;
   }

   *value = param + key.size();
   return true;
}

/**
 * @brief Reads a time of the host name cache from the communication_params.
 *
 * @param param the whole parameter, for the warning
 * @param value the value after the '='
 * @param time  set to the time in seconds if the value is a positive number, kept otherwise
 */
static void
parse_host_cache_time(const char *param, const char *value, int &time) {
   DENTER(TOP_LAYER);

   char *end = nullptr;
   errno = 0;
   unsigned long seconds = strtoul(value, &end, 10);
   if (*value == '\0' || *value == '-' || end == nullptr || *end != '\0' || errno != 0 ||
       seconds == 0 || seconds > INT_MAX) {
      WARNING(MSG_UTI_INVALIDHOSTCACHETIME_S, param);
   } else {
      time = static_cast<int>(seconds);
   }

   DRETURN_VOID;
}

/**
 * @brief Read the comma separated communication_params of the bootstrap file
 *
 * address_from_hostname and trust_client_hostname relax a check the communication
 * library performs on incoming connections, so both default to off and only take effect
 * where an administrator has asked for them. The host_cache_* times set the host name
 * cache of the communication library; unset, the library uses its defaults.
 *
 * An unknown parameter is reported rather than passed over quietly. A setting that
 * is accepted without complaint but has no effect is hard to tell apart from one
 * that works, and costs whoever wrote it a long detour.
 *
 * @param new_communication_params the entry, nullptr or `"none"` for nothing configured
 */
void
ocs::Bootstrap::set_communication_params(const char *new_communication_params) {
   DENTER(TOP_LAYER);

   // "none" is how this file says that nothing is configured - default_domain and
   // spooling_lib use it the same way, and an administrator writing it here should not
   // be told that "none" is a parameter nobody knows
   if (new_communication_params == nullptr ||
       SGE_STRCASECMP(new_communication_params, NONE_STR) == 0) {
      DRETURN_VOID;
   }

   std::string param_buffer;
   for (const std::string_view token : ocs::uti::Tokens(new_communication_params, ",")) {
      param_buffer.assign(token);
      const char *const param = param_buffer.c_str();
      const char *str_value;

      if (param_matches(param, "address_from_hostname=", &str_value)) {
         if (sge_hostname_format_valid(str_value)) {
            set_string_entry(address_from_hostname, str_value);
         } else {
            WARNING(MSG_UTI_INVALIDADDRESSFORMAT_S, str_value);
         }
      } else if (param_matches(param, "trust_client_hostname=", &str_value)) {
         uint32_t value;
         parse_ulong_val(nullptr, &value, CEntry::Type::BOOL, str_value);
         trust_client_hostname = value != 0;
      } else if (param_matches(param, "host_cache_life_time=", &str_value)) {
         parse_host_cache_time(param, str_value, host_cache_life_time);
      } else if (param_matches(param, "host_cache_update_time=", &str_value)) {
         parse_host_cache_time(param, str_value, host_cache_update_time);
      } else if (param_matches(param, "host_cache_reresolve_time=", &str_value)) {
         parse_host_cache_time(param, str_value, host_cache_reresolve_time);
      } else {
         WARNING(MSG_UTI_UNKNOWNCOMMUNICATIONPARAM_S, param);
      }
   }

   DRETURN_VOID;
}

void
ocs::Bootstrap::set_thread_count(int &thread_count, int new_thread_count, int default_thread_count, int max_thread_count) {
   if (new_thread_count <= 0) {
      thread_count = default_thread_count;
   } else if (new_thread_count > max_thread_count) {
      thread_count = max_thread_count;
   } else {
      thread_count = new_thread_count;
   }
}

// IMPORTANT NOTE: The maximum thread count must not exceed FIFO_LOCK_QUEUE_LENGTH in sge_lock.h, otherwise the
// locking mechanism for the thread pools will break down and cause deadlocks

void
ocs::Bootstrap::set_listener_thread_count(int new_thread_count) {
   set_thread_count(listener_thread_count, new_thread_count, 4, 32);
}

void
ocs::Bootstrap::set_worker_thread_count(int new_thread_count) {
   set_thread_count(worker_thread_count, new_thread_count, 4, 32);
}

void
ocs::Bootstrap::set_reader_thread_count(int new_thread_count) {
   set_thread_count(reader_thread_count, new_thread_count, 4, 32);
}


void
ocs::Bootstrap::set_scheduler_thread_count(int new_thread_count) {
   // Deliberately not set_thread_count(): that helper reads 0 as "no value given,
   // take the default", which is right for the pools but wrong here. 0 is a value
   // in the documented range of scheduler_threads and means "run no scheduler", so
   // it has to survive.
   if (new_thread_count < 0) {
      new_thread_count = 0;
   } else if (new_thread_count > 1) {
      new_thread_count = 1;
   }
   scheduler_thread_count = new_thread_count;
}

/**
 * @brief The enabled security modes, rendered for logging
 *
 * @return a comma separated list of mode names in #bs_sec_mode_t order, or
 *         `"none"` when no mode is enabled
 */
std::string
ocs::Bootstrap::get_security_modes() {
   DENTER(TOP_LAYER);
   std::string result;

   for (std::size_t i = 0; i < BS_SEC_MODE_NUM_ENTRIES; i++) {
      if (security_modes.test(i)) {
         if (!result.empty())
            result += ",";
         result += get_name_for_sec_mode(static_cast<bs_sec_mode_t>(i));
      }
   }

   if (result.empty()) {
      DRETURN(NONE_STR);
   }
   DRETURN(result);
}

/** @brief Log every entry of the bootstrap file at debug level */
void
ocs::Bootstrap::log_all_parameter() {
   DENTER(TOP_LAYER);

   DPRINTF("BOOTSTRAP FILE ===\n");
   DPRINTF("   admin_user                >%s<\n", get_string_entry(admin_user));
   DPRINTF("   default_domain            >%s<\n", get_string_entry(default_domain));
   DPRINTF("   ignore_fqdn               >%s<\n", ignore_fqdn ? "true" : "false");
   DPRINTF("   spooling_method           >%s<\n", get_string_entry(spooling_method));
   DPRINTF("   spooling_lib              >%s<\n", get_string_entry(spooling_lib));
   DPRINTF("   spooling_params           >%s<\n", get_string_entry(spooling_params));
   DPRINTF("   binary_path               >%s<\n", get_string_entry(binary_path));
   DPRINTF("   qmaster_spool_dir         >%s<\n", get_string_entry(qmaster_spool_dir));
   DPRINTF("   security_modes            >%s<\n", get_security_modes().c_str());
   DPRINTF("   certificate_lifetime      >%d<\n", certificate_lifetime);
   DPRINTF("   certificate_start_offset  >%d<\n", certificate_start_offset);
   DPRINTF("   listener_threads          >%d<\n", listener_thread_count);
   DPRINTF("   worker_threads            >%d<\n", worker_thread_count);
   DPRINTF("   reader_threads            >%d<%s\n", reader_thread_count, reader_thread_count_auto ? " (auto)" : "");
   DPRINTF("   scheduler_threads         >%d<\n", scheduler_thread_count);
   DPRINTF("   address_from_hostname     >%s<\n", get_string_entry(address_from_hostname));
   DPRINTF("   trust_client_hostname     >%s<\n", trust_client_hostname ? "true" : "false");
   DPRINTF("   host_cache_life_time      >%d<\n", host_cache_life_time);
   DPRINTF("   host_cache_update_time    >%d<\n", host_cache_update_time);
   DPRINTF("   host_cache_reresolve_time >%d<\n", host_cache_reresolve_time);

   DRETURN_VOID;
}

/**
 * @brief Read the cell's `bootstrap` file into the class
 *
 * Runs once, from the first getter. Exits the process if the file cannot be found or a mandatory entry is
 * missing. A numeric or boolean entry that does not parse keeps its default value; the entries are parsed
 * with the parse_ulong_val() overload without a reason (CS-3424).
 *
 * @return nothing
 */
void
ocs::Bootstrap::init_from_file() {
   DENTER(TOP_LAYER);

/// @cond   function local: entries read from the bootstrap file, and how many of them are mandatory
#define NUM_BOOTSTRAP 15
#define NUM_REQ_BOOTSTRAP 9
/// @endcond
   bootstrap_entry_t name[NUM_BOOTSTRAP] = {
           {"admin_user",        true},
           {"default_domain",    true},
           {"ignore_fqdn",       true},
           {"spooling_method",   true},
           {"spooling_lib",      true},

           {"spooling_params",   true},
           {"binary_path",       true},
           {"qmaster_spool_dir", true},
           {"security_mode",     true},
           {"security_params",   false},

           {"listener_threads",  false},
           {"worker_threads",    false},
           {"reader_threads",    false},
           {"scheduler_threads", false},
           {"communication_params", false},
   };
   char value[NUM_BOOTSTRAP][4097];
   std::string error;

   // ensure that the number of entries in the sec_mode_names array matches the number of entries in the bs_sec_mode_t enum
   // and that both match the size of the bitset in sge_bootstrap_ts1_t
   static_assert(std::size(sec_mode_names) == BS_SEC_MODE_NUM_ENTRIES + 1, "sec_mode_names must match BS_SEC_MODE_NUM_ENTRIES");

   for (int i = 0; i < NUM_BOOTSTRAP; ++i) {
      *value[i] = '\0';
   }

   // early exist if we don't know where the bootstrap file is
   const char *bootstrap_file = bootstrap_get_bootstrap_file();
   if (bootstrap_file == nullptr) {
      CRITICAL(SFNMAX, MSG_UTI_CANNOTRESOLVEBOOTSTRAPFILE);
      sge_exit(1);
   }

   /* read bootstrapping information */
   if (sge_get_confval_array(bootstrap_file, NUM_BOOTSTRAP, NUM_REQ_BOOTSTRAP, name, value, error)) {
      // empty, not "(null)" as before, when no required entry is missing but the count went below 0 (duplicates)
      CRITICAL(SFNMAX, error.c_str());
      sge_exit(1);
   } else {
      uint32_t val;

      set_admin_user(value[0]);
      set_default_domain(value[1]);
      parse_ulong_val(nullptr, &val, CEntry::Type::BOOL, value[2]);
      set_ignore_fqdn(val != 0);
      set_spooling_method(value[3]);
      set_spooling_lib(value[4]);

      set_spooling_params(value[5]);
      set_binary_path(value[6]);
      set_qmaster_spool_dir(value[7]);
      set_security_mode(value[8]);
      set_security_params(value[9]);

      parse_ulong_val(nullptr, &val, CEntry::Type::INT, value[10]);
      set_listener_thread_count((int) val);
      parse_ulong_val(nullptr, &val, CEntry::Type::INT, value[11]);
      set_worker_thread_count((int) val);
      // auto leaves the count at its default; get_reader_thread_count() derives it when the qmaster asks
      reader_thread_count_auto = strcasecmp(value[12], "auto") == 0;
      if (reader_thread_count_auto) {
         set_reader_thread_count(0);
      } else {
         parse_ulong_val(nullptr, &val, CEntry::Type::INT, value[12]);
         set_reader_thread_count((int) val);
      }
      // Note that an absent entry parses to 0 and therefore means "run no
      // scheduler", the same as an explicit 0. That is how it has always been,
      // and it does not surface in practice because the installation writes the
      // entry and the upgrade adds it.
      parse_ulong_val(nullptr, &val, CEntry::Type::INT, value[13]);
      set_scheduler_thread_count((int) val);

      set_communication_params(value[14]);
   }

   log_all_parameter();

   // mark bootstrap as initialized
   bootstrap_initialized.store(true, std::memory_order_release);
   DRETURN_VOID;
}

inline void
ocs::Bootstrap::ensure_initialized() {
   // if bootstrap is already initialized, we can skip the call_once and just return
   if (!bootstrap_initialized.load(std::memory_order_acquire)) {
      std::call_once(bootstrap_once, init_from_file);
   }
}

/**
 * @brief The user the cluster's daemons administer files as
 *
 * @return the `admin_user` entry; owned by the class, do not free
 */
const char *
ocs::Bootstrap::get_admin_user() {
   ensure_initialized();
   return get_string_entry(admin_user);
}

/**
 * @brief The domain appended to unqualified hostnames
 *
 * @return the `default_domain` entry, which may be `"none"`; owned by the
 *         class, do not free. Use #has_default_domain to test it rather than
 *         comparing against `"none"` here.
 */
const char *
ocs::Bootstrap::get_default_domain() {
   ensure_initialized();
   return get_string_entry(default_domain);
}

/**
 * @brief Is a usable default domain configured?
 *
 * @return true when `default_domain` is set and is not `"none"`
 */
bool ocs::Bootstrap::has_default_domain() {
   ensure_initialized();
   return has_default_domain_set;
}

/**
 * @brief Are hostnames compared on their short name only?
 *
 * @return the `ignore_fqdn` entry
 */
bool
ocs::Bootstrap::get_ignore_fqdn() {
   ensure_initialized();
   return ignore_fqdn;
}

/**
 * @brief The spooling method qmaster uses, e.g. `classic` or `berkeleydb`
 *
 * @return the `spooling_method` entry; owned by the class, do not free
 */
const char *
ocs::Bootstrap::get_spooling_method() {
   ensure_initialized();
   return get_string_entry(spooling_method);
}

/**
 * @brief The shared library implementing the spooling method
 *
 * @return the `spooling_lib` entry; owned by the class, do not free
 */
const char *
ocs::Bootstrap::get_spooling_lib() {
   ensure_initialized();
   return get_string_entry(spooling_lib);
}

/**
 * @brief Arguments handed to the spooling library at startup
 *
 * @return the `spooling_params` entry; owned by the class, do not free
 */
const char *
ocs::Bootstrap::get_spooling_params() {
   ensure_initialized();
   return get_string_entry(spooling_params);
}

/**
 * @brief The directory the cluster's binaries are installed in
 *
 * @return the `binary_path` entry; owned by the class, do not free
 */
const char *
ocs::Bootstrap::get_binary_path() {
   ensure_initialized();
   return get_string_entry(binary_path);
}

/**
 * @brief The directory qmaster spools into
 *
 * @return the `qmaster_spool_dir` entry; owned by the class, do not free
 */
const char *
ocs::Bootstrap::get_qmaster_spool_dir() {
   ensure_initialized();
   return get_string_entry(qmaster_spool_dir);
}

/**
 * @brief Is one specific security mode enabled?
 *
 * Several modes can be enabled at once, so this is the only correct way to
 * ask — do not parse the string from #get_security_modes.
 *
 * @param mode the mode to test
 * @return true when @p mode is enabled; false for an out-of-range @p mode,
 *         including #BS_SECMODE_NONE
 */
bool
ocs::Bootstrap::has_security_mode(bs_sec_mode_t mode) {
   ensure_initialized();
   auto idx = static_cast<std::size_t>(mode);
   return (idx < BS_SEC_MODE_NUM_ENTRIES) ? security_modes.test(idx) : false;
}

/**
 * @brief How long a generated certificate stays valid
 *
 * Read from `certificate_lifetime=` in the `security_params` entry and clamped
 * to [#MIN_CERTIFICATE_LIFETIME, #MAX_CERTIFICATE_LIFETIME].
 *
 * @return the lifetime in seconds; one year when not configured
 */
int
ocs::Bootstrap::get_cert_lifetime() {
   ensure_initialized();
   return certificate_lifetime;
}

/**
 * @brief How far before "now" a generated certificate becomes valid
 *
 * The offset absorbs clock skew between the hosts of the cluster. Read from
 * `certificate_start_offset=` in the `security_params` entry and clamped to
 * [#MIN_CERTIFICATE_START_OFFSET, #MAX_CERTIFICATE_START_OFFSET].
 *
 * @return the offset in seconds; negative or zero, and
 *         #DEFAULT_CERTIFICATE_START_OFFSET when not configured
 */
int
ocs::Bootstrap::get_cert_start_offset() {
   ensure_initialized();
   return certificate_start_offset;
}

/**
 * @brief Size of the qmaster listener thread pool
 *
 * @return the `listener_threads` entry, 4 when unset or not positive, capped
 *         at 32
 */
int
ocs::Bootstrap::get_listener_thread_count() {
   ensure_initialized();
   return listener_thread_count;
}

/**
 * @brief Size of the qmaster worker thread pool
 *
 * @return the `worker_threads` entry, 4 when unset or not positive, capped
 *         at 32
 */
int
ocs::Bootstrap::get_worker_thread_count() {
   ensure_initialized();
   return worker_thread_count;
}

/**
 * @brief Size of the qmaster reader thread pool
 *
 * With `reader_threads auto` the size is derived from the CPUs the calling process may use, see
 * reader_threads_for_cpus(). It is derived on every call rather than when the file is read, so the clients,
 * which read the bootstrap file but never start reader threads, do not look at the CPU limits.
 *
 * @return the `reader_threads` entry, 4 when unset or not positive, capped
 *         at 32; with `auto` the derived size
 */
int
ocs::Bootstrap::get_reader_thread_count() {
   ensure_initialized();
   if (reader_thread_count_auto) {
      return reader_threads_for_cpus(ocs_available_cpus());
   }
   return reader_thread_count;
}

/**
 * @brief Whether the bootstrap file asks for the reader thread count to be derived
 *
 * @return true for `reader_threads auto`
 */
bool
ocs::Bootstrap::is_reader_thread_count_auto() {
   ensure_initialized();
   return reader_thread_count_auto;
}

/**
 * @brief Reader thread count `reader_threads auto` gives for a number of CPUs
 *
 * Half the CPUs, at least 4 and at most 32. Measured on 16 CPUs with server context queries, 8 reader
 * threads gave about 1.6 times the throughput of 4, while 12 gave less than 8: each concurrent request
 * builds its own snapshot, and with more threads the page faults and TLB shootdowns of those allocations
 * cost more than the extra threads gain. 32 is the cap of every thread pool (FIFO_LOCK_QUEUE_LENGTH in sge_lock_fifo.cc).
 *
 * @param cpus the CPUs the qmaster may use
 * @return the number of reader threads
 */
int
ocs::Bootstrap::reader_threads_for_cpus(const int cpus) {
   return std::clamp(cpus / 2, 4, 32);
}

/**
 * @brief Size of the scheduler thread pool
 *
 * @return 1 when a scheduler is to run, 0 when `scheduler_threads` switches it
 *         off. Clamped to a maximum of one, since a second scheduler thread is
 *         not supported. An absent entry gives 0, like an explicit 0.
 */
int
ocs::Bootstrap::get_scheduler_thread_count() {
   ensure_initialized();
   return scheduler_thread_count;
}

/**
 * Format from which the address of a client is derived instead of resolving its
 * host name, or nullptr when no format is configured and names are resolved as usual.
 *
 * @return the configured format, or nullptr when names are resolved as usual
 */
const char *
ocs::Bootstrap::get_address_from_hostname() {
   ensure_initialized();
   return get_string_entry(address_from_hostname);
}

/**
 * Whether the host name a client announces is accepted as its identity without
 * being checked against the address the connection arrives from.
 *
 * @return true when the announced host name is trusted
 */
bool
ocs::Bootstrap::get_trust_client_hostname() {
   ensure_initialized();
   return trust_client_hostname;
}

/**
 * @brief Life time of an entry of the host name cache of the commlib.
 * @return the time in seconds, 0 if communication_params does not set it
 */
int
ocs::Bootstrap::get_host_cache_life_time() {
   ensure_initialized();
   return host_cache_life_time;
}

/**
 * @brief Time after which an entry of the host name cache of the commlib is resolved again.
 * @return the time in seconds, 0 if communication_params does not set it
 */
int
ocs::Bootstrap::get_host_cache_update_time() {
   ensure_initialized();
   return host_cache_update_time;
}

/**
 * @brief Time after which an entry of the host name cache of the commlib which could not be
 *        resolved is resolved again.
 * @return the time in seconds, 0 if communication_params does not set it
 */
int
ocs::Bootstrap::get_host_cache_reresolve_time() {
   ensure_initialized();
   return host_cache_reresolve_time;
}
