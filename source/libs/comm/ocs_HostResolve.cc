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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Host name resolution of the commlib and its host name cache
 *
 * Moved out of cl_communication.cc unchanged (CS-3762).
 */

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>

#include "uti/ocs_or_null.h"
#include "uti/ocs_string_format.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_hostname.h"
#include "uti/sge_io.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_unistd.h"

#include "comm/cl_commlib.h"
#include "comm/cl_data_types.h"
#include "comm/ocs_CommLimits.h"
#include "comm/ocs_HostAliasList.h"
#include "comm/ocs_HostList.h"
#include "comm/ocs_HostResolve.h"
#include "comm/msg_commlib.h"

#include "comm/ocs_CommDebug.h"

static int cl_com_gethostbyname(const char *hostname, std::optional<cl_com_hostent_t> &hostent, int *system_error);

static int cl_com_gethostbyaddr(const struct in_addr *addr, std::optional<cl_com_hostent_t> &hostent,
                                int *system_error_retval);

static bool cl_com_is_ip_address_string(const char *hostname, struct in_addr *addr);


/** @brief Take the part of a resolver result the commlib uses
 *
 * Copies the official name, the aliases and the addresses; the addresses stay in network byte order. The commlib
 * knows IPv4 only, the addresses of any other family are left out instead of cut to 4 bytes (CS-3501).
 *
 * @param he the resolver result
 * @return the name, the aliases and the addresses of @p he
 */
cl_com_hostent_t ocs::comm::HostResolve::hostent_value(const struct hostent &he) {
   cl_com_hostent_t value;
   if (he.h_name != nullptr) {
      value.name = he.h_name;
   }
   for (char **alias = he.h_aliases; alias != nullptr && *alias != nullptr; ++alias) {
      value.aliases.emplace_back(*alias);
   }
   const bool is_ipv4 = he.h_addrtype == AF_INET && he.h_length == static_cast<int>(sizeof(struct in_addr));
   for (char **address = he.h_addr_list; is_ipv4 && address != nullptr && *address != nullptr; ++address) {
      struct in_addr in{};
      memcpy(&in, *address, sizeof(in));
      value.addresses.push_back(in);
   }
   return value;
}

/** @brief Release a host cache entry
 * @param hostspec the entry, set to nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int ocs::comm::HostResolve::free_hostspec(cl_com_host_spec_t **hostspec) {

   if (hostspec == nullptr || *hostspec == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   delete *hostspec;
   *hostspec = nullptr;
   return CL_RETVAL_OK;
}

/** @brief The name of a resolver error code
 * @param h_error the `h_errno` value
 * @return its name as a string literal the caller must not free, or nullptr for a code that is not known
 */
const char *ocs::comm::HostResolve::h_error_string(const int h_error) {

   if (h_error == HOST_NOT_FOUND) {
      return "h_errno = HOST_NOT_FOUND";
   } else if (h_error == TRY_AGAIN) {
      return "h_errno = TRY_AGAIN";
   } else if (h_error == NO_RECOVERY) {
      return "h_errno = NO_RECOVERY";
   } else if (NO_DATA == NO_ADDRESS && h_error == NO_DATA) {
      return "h_errno = NO_DATA or NO_ADDRESS";
   } else if (h_error == NO_DATA) {
      return "h_errno = NO_DATA";
   } else if (h_error == NO_ADDRESS) {
      return "h_errno = NO_ADDRESS";
   }
   return nullptr;
}

/** @brief Resolve the local host
 * @param unique_hostname receives the canonical name; it is cleared on entry, so it is empty after an error
 * @param copy_addr receives the address, may be nullptr
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_value receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int ocs::comm::HostResolve::gethostname(std::string *unique_hostname, struct in_addr *copy_addr,
                                        struct hostent **he_copy, int *system_error_value) {  /* CR check */
   DENTER(COMMD_LAYER);

   // target of gethostname(), a fixed system buffer
   char localhostname[CL_MAXHOSTNAMELEN + 1];

   if (unique_hostname != nullptr) {
      unique_hostname->clear();
   }
   errno = 0;
   if (::gethostname(localhostname, CL_MAXHOSTNAMELEN) != 0) {
      if (system_error_value != nullptr) {
         *system_error_value = errno;
      }
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_LOCAL_HOSTNAME_ERROR));
      DRETURN(CL_RETVAL_LOCAL_HOSTNAME_ERROR);
   }
   // POSIX leaves a cut name unterminated
   localhostname[CL_MAXHOSTNAMELEN] = '\0';
   DPRINTF_LAYER(COMMD_LAYER, "local gethostname() returned: %s", ocs::uti::or_null(localhostname));
   DRETURN(cached_by_name(localhostname, unique_hostname, copy_addr, he_copy, system_error_value));
}

/** @brief Resolve a host name without the cache
 *
 * A name that is an IP address string is first resolved to the name of that address, and that name is resolved.
 *
 * @param hostname_unresolved the name
 * @param hostent             set to the resolver result on success, reset otherwise
 * @param system_error        receives the error the resolver reports, may be nullptr
 * @return #CL_RETVAL_OK, or #CL_RETVAL_PARAMS, #CL_RETVAL_UNKNOWN_HOST_ERROR, #CL_RETVAL_IP_NOT_RESOLVED_ERROR
 */
static int cl_com_gethostbyname(const char *hostname_unresolved, std::optional<cl_com_hostent_t> &hostent,
                                int *system_error) {
   hostent.reset();
   if (hostname_unresolved == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;    /* we don't accept nullptr pointers */
   }

   /* check if the incoming hostname is an ip address string */
   const char *hostname = hostname_unresolved;
   std::string name_of_address;
   if (struct in_addr tmp_addr{}; cl_com_is_ip_address_string(hostname_unresolved, &tmp_addr)) {
      std::optional<cl_com_hostent_t> by_address;
      DPRINTF_LAYER(COMMD_LAYER, "got ip address string as host name argument");
      if (const int ret_val = cl_com_gethostbyaddr(&tmp_addr, by_address, nullptr); ret_val != CL_RETVAL_OK) {
         return ret_val;
      }
      name_of_address = std::move(by_address->name);
      hostname = name_of_address.c_str();
      DPRINTF_LAYER(COMMD_LAYER, "ip address string  : %s", ocs::uti::or_null(hostname_unresolved));
      DPRINTF_LAYER(COMMD_LAYER, "resulting host name: %s", ocs::uti::or_null(hostname));
   }

   struct hostent *he = sge_gethostbyname(hostname, system_error);
   if (he == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_UNKNOWN_HOST_ERROR));
      return CL_RETVAL_UNKNOWN_HOST_ERROR;
   }
   hostent = ocs::comm::HostResolve::hostent_value(*he);
   sge_free_hostent(&he);
   // no address, or none of the IPv4 family (CS-3501): the callers take the first address
   if (hostent->addresses.empty()) {
      hostent.reset();
      return CL_RETVAL_IP_NOT_RESOLVED_ERROR;
   }
#if CL_DO_COMMUNICATION_DEBUG
   ocs::comm::HostResolve::print_host_info(&*hostent);
#endif
   return CL_RETVAL_OK;
}

/** @brief Resolve an address without the cache
 *
 * @param addr                the address, in network byte order
 * @param hostent             set to the resolver result on success, reset otherwise
 * @param system_error_retval receives the error the resolver reports, may be nullptr
 * @return #CL_RETVAL_OK, or #CL_RETVAL_PARAMS, #CL_RETVAL_UNKNOWN_HOST_ERROR, #CL_RETVAL_IP_NOT_RESOLVED_ERROR
 */
static int cl_com_gethostbyaddr(const struct in_addr *addr, std::optional<cl_com_hostent_t> &hostent,
                                int *system_error_retval) {
   hostent.reset();
   if (addr == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;    /* we don't accept nullptr pointers */
   }

   struct hostent *he = sge_gethostbyaddr(addr, system_error_retval);
   if (he == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_UNKNOWN_HOST_ERROR));
      return CL_RETVAL_UNKNOWN_HOST_ERROR;
   }
   hostent = ocs::comm::HostResolve::hostent_value(*he);
   sge_free_hostent(&he);
   // no address, or none of the IPv4 family (CS-3501): the callers take the first address
   if (hostent->addresses.empty()) {
      hostent.reset();
      return CL_RETVAL_IP_NOT_RESOLVED_ERROR;
   }
#if CL_DO_COMMUNICATION_DEBUG
   ocs::comm::HostResolve::print_host_info(&*hostent);
#endif
   return CL_RETVAL_OK;
}

/** @brief A host name in the form host names are compared in
 *
 * The form is the name followed by an optional suffix, a dot and the default domain; two forms are compared
 * without building a string of either.
 */
struct OcsHostCompareForm {
   std::string_view name;     ///< the name, or its part up to the first dot
   std::string_view domain;   ///< the default domain to append after a dot, empty for none
};

/** @brief The compare form of a host name
 *
 * #CL_SHORT cuts the name at its first dot; #CL_LONG appends the default domain to a name without a dot. The form
 * views @p host and @p domain, so it must not outlive them.
 *
 * @param host the name
 * @param method short or fully qualified comparison
 * @param domain the default domain, empty for none
 * @param[out] form receives the compare form
 * @return #CL_RETVAL_OK, or #CL_RETVAL_UNKNOWN for an unknown method
 */
static int ocs_host_compare_form(const std::string_view host, const cl_host_resolve_method_t method,
                                 const std::string_view domain, OcsHostCompareForm &form) {
   switch (method) {
      case CL_SHORT:
         form = {host.substr(0, host.find('.')), {}};
         return CL_RETVAL_OK;
      case CL_LONG:
         if (host.find('.') != std::string_view::npos) {
            // a long name stays as it is
            form = {host, {}};
         } else if (domain.empty()) {
            DPRINTF_LAYER(COMMD_LAYER, "can't compare a short host name as a long one without default domain");
            form = {host, {}};
         } else {
            form = {host, domain};
         }
         return CL_RETVAL_OK;
      default:
         DPRINTF_LAYER(COMMD_LAYER, "unexpected hostname resolve method");
         return CL_RETVAL_UNKNOWN;
   }
}

/** @brief Whether two compare forms denote the same name, ignoring case as strcasecmp() does
 * @param one a form
 * @param other the other form
 * @return true if the names are equal
 */
static bool ocs_host_compare_forms_equal(const OcsHostCompareForm &one, const OcsHostCompareForm &other) {
   const auto length = [](const OcsHostCompareForm &form) {
      return form.name.size() + (form.domain.empty() ? 0 : form.domain.size() + 1);
   };
   const auto at = [](const OcsHostCompareForm &form, const std::size_t pos) {
      if (pos < form.name.size()) {
         return form.name[pos];
      }
      return pos == form.name.size() ? '.' : form.domain[pos - form.name.size() - 1];
   };
   const std::size_t size = length(one);
   if (size != length(other)) {
      return false;
   }
   for (std::size_t pos = 0; pos < size; pos++) {
      if (tolower(static_cast<unsigned char>(at(one, pos))) != tolower(static_cast<unsigned char>(at(other, pos)))) {
         return false;
      }
   }
   return true;
}

/** @brief Tell whether a cached host name is the host being forgotten
 *
 * @param name      a name of a cache entry, empty for none
 * @param wanted    the compare form of the name of the host being forgotten
 * @param method    the resolve method of the host list
 * @param domain    the default domain of the host list, empty for none
 * @return true if the names denote the same host
 */
static bool cl_com_host_list_name_matches(const std::string &name, const OcsHostCompareForm &wanted,
                                          const cl_host_resolve_method_t method, const std::string_view domain) {
   if (name.empty()) {
      return false;
   }
   OcsHostCompareForm form;
   return ocs_host_compare_form(name, method, domain, form) == CL_RETVAL_OK &&
          ocs_host_compare_forms_equal(form, wanted);
}

/** @brief Remove a host from the host name cache of the commlib
 *
 * Removes every entry the host left in the cache: the entries looked up by its name and the
 * entries looked up by its address, which hold the name the address resolved to. An address
 * which the host's name resolved to is dropped as well, whatever name it resolved to, so that
 * a new host using the address is resolved again at its first connection.
 *
 * Without this, a name stays cached until the entry is resolved again after the update time of
 * the cache, and a new host which takes over the address of a removed one is refused until then:
 * the name the address resolves to does not match the name the new host announces.
 *
 * Removing an entry is always safe, the next lookup of the name or address resolves it again.
 * A refresh of the cache which is resolving entries at the same time puts its copy of the list
 * back when it is done, and with it the removed entries; they are then dropped or resolved again
 * after the update time as before.
 *
 * The host list is locked by a scoped guard for the whole function.
 *
 * @param hostname the name of the host
 * @param removed  if not nullptr, set to the number of removed entries
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS, or CL_RETVAL_UNKNOWN for an unknown resolve method
 */
int ocs::comm::HostResolve::forget(const char *hostname, int *removed) {
   DENTER(COMMD_LAYER);
   if (removed != nullptr) {
      *removed = 0;
   }
   if (hostname == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      // no cache, nothing to forget
      DRETURN(CL_RETVAL_OK);
   }

   ocs::comm::HostList::Lock host_list_lock = host_list->lock();
   const ocs::comm::HostListConfig &config = host_list->config(host_list_lock);

   OcsHostCompareForm wanted;
   if (const int ret_val = ocs_host_compare_form(hostname, config.resolve_method, config.local_domain_name, wanted);
       ret_val != CL_RETVAL_OK) {
      DRETURN(ret_val);
   }
   const auto matches = [&config, &wanted](const cl_com_host_spec_t &spec) {
      return cl_com_host_list_name_matches(spec.unresolved_name, wanted, config.resolve_method,
                                           config.local_domain_name) ||
             cl_com_host_list_name_matches(spec.resolved_name, wanted, config.resolve_method,
                                           config.local_domain_name);
   };

   // first the entries of the name, and the addresses they hold
   std::vector<in_addr_t> addresses;
   for (const ocs::comm::HostSpecPtr &spec : host_list->entries(host_list_lock)) {
      if (spec->address && matches(*spec)) {
         addresses.push_back(spec->address->s_addr);
      }
   }

   // then remove every entry which holds the name or one of these addresses
   const std::size_t count = host_list->remove_if(host_list_lock, [&](const cl_com_host_spec_t &spec) {
      bool forget = matches(spec);
      if (!forget && spec.address) {
         forget = std::find(addresses.begin(), addresses.end(), spec.address->s_addr) != addresses.end();
      }
      if (forget) {
         if (!spec.unresolved_name.empty()) {
            DPRINTF_LAYER(COMMD_LAYER, "removing host entry: %s", spec.unresolved_name.c_str());
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "removing address entry of host: %s",
                          ocs::uti::or_null(!spec.resolved_name.empty() ? spec.resolved_name.c_str() : "(unresolved)"));
         }
      }
      return forget;
   });
   host_list_lock.unlock();

   if (removed != nullptr) {
      *removed = static_cast<int>(count);
   }
   DRETURN(CL_RETVAL_OK);
}

/**
 * @brief Choose short or fully qualified host comparison
 *
 * The host list is locked by a scoped guard while its data is changed.
 *
 * @param method which
 * @param local_domain_name the domain to strip for short comparison
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int ocs::comm::HostResolve::set_method(cl_host_resolve_method_t method, char *local_domain_name) {
   DENTER(COMMD_LAYER);
   if (local_domain_name == nullptr && method == CL_LONG) {
      DPRINTF_LAYER(COMMD_LAYER, "can't compare short host names without default domain when method is CL_LONG");
   }
   const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "communication library setup error");
      DRETURN(CL_RETVAL_PARAMS);
   }
   ocs::comm::HostList::Lock host_list_lock = host_list->lock();
   ocs::comm::HostListConfig &config = host_list->config(host_list_lock);

   config.local_domain_name = local_domain_name != nullptr ? local_domain_name : "";
   if (config.domain() != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "using local domain name: %s", ocs::uti::or_null(config.domain()));
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "no local domain specified");
   }

   config.resolve_method = method;
   switch (config.resolve_method) {
      case CL_SHORT:
         DPRINTF_LAYER(COMMD_LAYER, "using short hostname for host compare operations");
         break;
      case CL_LONG:
         DPRINTF_LAYER(COMMD_LAYER, "using long hostname for host compare operations");
         break;
      default:
         DPRINTF_LAYER(COMMD_LAYER, "undefined resolving method");
         break;
   }
   host_list_lock.unlock();
   DRETURN(CL_RETVAL_OK);
}

/** @brief Are these the same host? Names given as views
 *
 * Compares according to the configured resolve method - short names up to the
 * first dot, or fully qualified. This is why two spellings of one host do not
 * produce two endpoints.
 *
 * Host name comparison is on the path of every connection; the names are compared in place, only the default
 * domain is copied. Without a host list (before cl_com_setup_commlib()) the names are compared as they are,
 * ignoring case.
 *
 * The host list is locked by a scoped guard only while the resolve method and the domain are copied.
 *
 * @param host1 one name
 * @param host2 the other
 * @return #CL_RETVAL_OK if they are the same host, #CL_RETVAL_UNKNOWN if not or for an unknown resolve method
 */
int ocs::comm::HostResolve::compare(const std::string_view host1, const std::string_view host2) {
   const std::shared_ptr<ocs::comm::HostList> host_list = cl_com_get_host_list();
   if (host_list == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "communication library setup error, just do strcasecmp()");
      return ocs_host_compare_forms_equal({host1, {}}, {host2, {}}) ? CL_RETVAL_OK : CL_RETVAL_UNKNOWN;
   }
   ocs::comm::HostList::Lock host_list_lock = host_list->lock();
   const ocs::comm::HostListConfig &config = host_list->config(host_list_lock);
   const cl_host_resolve_method_t resolve_method = config.resolve_method;
   const std::string local_domain_name = config.local_domain_name;
   host_list_lock.unlock();

   OcsHostCompareForm form1;
   OcsHostCompareForm form2;
   if (const int retval = ocs_host_compare_form(host1, resolve_method, local_domain_name, form1);
       retval != CL_RETVAL_OK) {
      return retval;
   }
   if (const int retval = ocs_host_compare_form(host2, resolve_method, local_domain_name, form2);
       retval != CL_RETVAL_OK) {
      return retval;
   }

#if CL_DO_COMMUNICATION_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "compareing host 1: %s", std::string(host1).c_str());
   DPRINTF_LAYER(COMMD_LAYER, "compareing host 2: %s", std::string(host2).c_str());
#endif
   return ocs_host_compare_forms_equal(form1, form2) ? CL_RETVAL_OK : CL_RETVAL_UNKNOWN;
}

/** @brief Are these the same host?
 *
 * See the std::string_view overload of compare(), which this calls for two names that are set.
 *
 * @param host1 one name
 * @param host2 the other
 * @return #CL_RETVAL_OK if they are the same host, #CL_RETVAL_UNKNOWN if not or for an unknown resolve method,
 *         #CL_RETVAL_PARAMS for a nullptr name
 */
int ocs::comm::HostResolve::compare(const char *host1, const char *host2) {
   if (host1 == nullptr || host2 == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return compare(std::string_view(host1), std::string_view(host2));
}

/**
 * @brief Whether a host name is an IPv4 address in dotted decimal form
 *
 * Uses inet_pton() since CS-3423: exactly four decimal octets. inet_addr() also took the short and the hex and
 * octal forms ("127.1", "0x7f.0.0.1", "010.0.0.1" as 8.0.0.1), and could not tell 255.255.255.255 from an error,
 * which a sscanf() of the four numbers had to sort out; it took "255.255.255.255x" as well. A name in one of the
 * other forms is now resolved as a host name.
 *
 * @param resolve_hostname the name
 * @param[out] addr receives the address if the name is one
 * @return true if @p resolve_hostname is an IPv4 address
 */
static bool cl_com_is_ip_address_string(const char *resolve_hostname, struct in_addr *addr) {

   if (resolve_hostname == nullptr || addr == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "got nullptr pointer for hostname parameter");
      return false;
   }

   if (inet_pton(AF_INET, resolve_hostname, addr) != 1) {
      return false;
   }
   if (addr->s_addr == INADDR_BROADCAST) {
      DPRINTF_LAYER(COMMD_LAYER, "got ip address 255.255.255.255 as host name!");
   }
   return true;
}

/* Derives an IPv4 address from a host name that encodes it.
 *
 * The format is walked alongside the name: an ordinary character has to match, "%d"
 * takes one octet, "%%" matches a percent sign. Both have to run out together, so a
 * name that merely begins like the format is not accepted.
 *
 * The format is deliberately not handed to sscanf. It comes out of a configuration
 * file, and a function that reads its arguments from a format string would let that
 * file reach the stack. Walking it here costs a few lines and leaves nothing to
 * reason about.
 *
 * Returns true when the name fits the format and yields four octets.
 */
static bool cl_com_address_from_hostname(const char *hostname, const char *format,
                                         struct in_addr *addr) {
   const char *name_pos = hostname;
   const char *format_pos = format;
   unsigned long octet[4];
   int count = 0;

   while (*format_pos != '\0') {
      if (*format_pos == '%' && *(format_pos + 1) == 'd') {
         if (count >= 4 || isdigit((unsigned char) *name_pos) == 0) {
            return false;
         }

         unsigned long value = 0;
         int digits = 0;
         while (isdigit((unsigned char) *name_pos) != 0 && digits < 3) {
            value = value * 10 + (*name_pos - '0');
            name_pos++;
            digits++;
         }
         if (value > 255) {
            return false;
         }

         octet[count++] = value;
         format_pos += 2;
      } else if (*format_pos == '%' && *(format_pos + 1) == '%') {
         if (*name_pos != '%') {
            return false;
         }
         name_pos++;
         format_pos += 2;
      } else {
         if (*name_pos != *format_pos) {
            return false;
         }
         name_pos++;
         format_pos++;
      }
   }

   if (*name_pos != '\0' || count != 4) {
      return false;
   }

   addr->s_addr = htonl((octet[0] << 24) | (octet[1] << 16) | (octet[2] << 8) | octet[3]);
   return true;
}

/** @brief Make a `struct hostent` from a resolver result held by value
 *
 * The public interface hands a resolver result out as a `struct hostent`. It is assembled on the stack and handed
 * to sge_copy_hostent(), which makes the allocation match what sge_free_hostent() expects. The address type is
 * `AF_INET`, the address length that of `struct in_addr`, as the resolver reports them for IPv4.
 *
 * @param value the resolver result
 * @return a hostent the caller owns, or nullptr
 */
static struct hostent *ocs_commlib_hostent_copy(const cl_com_hostent_t &value) {
   std::vector<char *> aliases;
   aliases.reserve(value.aliases.size() + 1);
   for (const std::string &alias : value.aliases) {
      aliases.push_back(const_cast<char *>(alias.c_str()));
   }
   aliases.push_back(nullptr);

   std::vector<struct in_addr> addresses(value.addresses);
   std::vector<char *> addr_list;
   addr_list.reserve(addresses.size() + 1);
   for (struct in_addr &address : addresses) {
      addr_list.push_back(reinterpret_cast<char *>(&address));
   }
   addr_list.push_back(nullptr);

   struct hostent he{};
   he.h_name = const_cast<char *>(value.name.c_str());
   he.h_aliases = aliases.data();
   he.h_addrtype = AF_INET;
   he.h_length = sizeof(struct in_addr);
   he.h_addr_list = addr_list.data();

   return sge_copy_hostent(&he);
}

/** @brief Make a `struct hostent` for a name and an address that were never looked up
 *
 * A caller asking for a hostent gets one whether the answer came from a name service or from the format, so
 * taking the shortcut stays invisible to it.
 *
 * @param name the host name
 * @param addr the address, in network byte order
 * @return a hostent the caller owns, or nullptr
 */
static struct hostent *cl_com_make_hostent(const char *name, const struct in_addr *addr) {
   return ocs_commlib_hostent_copy(cl_com_hostent_t{name, {}, {*addr}});
}

/** @brief Build a host name from an address, the way back from cl_com_address_from_hostname()
 *
 * The octets are put into the format in the order they appear, so a name built here is
 * a name that function accepts again.
 *
 * @param addr the address, in network byte order
 * @param format the name format, a printf format holding exactly four `%d`
 * @return the name, or an empty string when the format cannot be filled
 */
static std::string cl_com_hostname_from_address(const struct in_addr *addr, const char *format) {
   const unsigned long host_order = ntohl(addr->s_addr);

   // every "%d" grows to at most three characters, a doubled percent shrinks to one
   const size_t size = strlen(format) + 4 + 1;
   std::string name(size, '\0');

   /* The format is a printf format holding exactly four "%d" and no other conversion.
      That is checked by sge_hostname_format_valid() wherever a format is taken in,
      from the bootstrap file and from the environment alike - an unchecked format
      here would decide what snprintf() reads. */
   const int written = snprintf(name.data(), size, format, (int) ((host_order >> 24) & 0xff),
                                (int) ((host_order >> 16) & 0xff), (int) ((host_order >> 8) & 0xff),
                                (int) (host_order & 0xff));
   if (written < 0) {
      return {};
   }
   name.resize(strlen(name.c_str()));
   return name;
}

/**
 * @brief Whether a debug host list names a host
 *
 * The lists of SGE_COMMLIB_DEBUG_RESOLVE and SGE_COMMLIB_DEBUG_NO_RESOLVE hold host names separated by blanks or
 * commas. A host must match one of them as a whole: a substring match took "node1" for a name in "node10".
 *
 * @param host_list the list, see cl_com_get_resolvable_hosts()
 * @param host the host name
 * @return true if one of the names in the list is @p host
 */
static bool ocs_debug_host_list_contains(const std::string &host_list, const char *const host) {
   if (host_list.empty() || host == nullptr || host[0] == '\0') {
      return false;
   }
   const std::string_view wanted(host);
   for (const std::string_view name : ocs::uti::Tokens(std::string_view(host_list), " \t,")) {
      if (name == wanted) {
         return true;
      }
   }
   return false;
}

/** @brief Resolve a host name, through the cache
 *
 * Resolution is on the path of every connection, so both successes and
 * failures are cached - see #cl_com_host_spec_t.
 *
 * The host list is locked by one scoped guard while the cache is searched and again while a newly resolved
 * entry is appended; the name service is called without the lock. Under the second lock the cache is searched
 * again, and an entry another thread added meanwhile is used instead of adding the name twice (CS-3347). On an
 * error nothing is returned in @p he_copy.
 *
 * @param unresolved_host the name to resolve
 * @param unique_hostname receives the canonical name; it is cleared on entry, so it is empty after an error
 * @param copy_addr receives the address, may be nullptr
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_value receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int ocs::comm::HostResolve::cached_by_name(const char *unresolved_host, std::string *unique_hostname,
                                           struct in_addr *copy_addr, struct hostent **he_copy,
                                           int *system_error_value) {
   DENTER(COMMD_LAYER);
   cl_com_host_spec_t *elem_host = nullptr;
   std::shared_ptr<ocs::comm::HostList> hostlist;
   std::string alias_name;
   char *help = nullptr;

   if (unique_hostname != nullptr) {
      unique_hostname->clear();
   }
   if (unresolved_host == nullptr || unique_hostname == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (he_copy != nullptr && *he_copy != nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   /* If the host name is set in SGE_COMMLIB_DEBUG_NO_RESOLVE, fail. */
   if (ocs_debug_host_list_contains(cl_com_get_unresolvable_hosts(), unresolved_host)) {
      DPRINTF_LAYER(COMMD_LAYER, "host is in not resolvable host list: %s", ocs::uti::or_null(unresolved_host));
      DRETURN(CL_RETVAL_GETHOSTNAME_ERROR);
   }

   /* If the host name is set in SGE_COMMLIB_DEBUG_RESOLVE, use the hostname as
    * the unique hostname and return success. */
   if (ocs_debug_host_list_contains(cl_com_get_resolvable_hosts(), unresolved_host)) {
      DPRINTF_LAYER(COMMD_LAYER, "host is in only resolvable host list: %s", ocs::uti::or_null(unresolved_host));

      *unique_hostname = unresolved_host;

      /* Problem:
       *
       * copy_addr and he_copy will NOT contain any information
       * ======================================================
       *
       * Reason: Can't assume any IP addr or alias names
       */
      DRETURN(CL_RETVAL_OK);
   }

   /* A client whose name carries its address does not need to be looked up, which is
    * the point of the format: the names in question are not in any name service. The
    * name is kept as it was announced, so everything downstream sees the client by
    * the identity it gave. */
   if ((help = (char *) cl_commlib_get_address_from_hostname()) != nullptr) {
      struct in_addr derived_addr{};

      if (cl_com_address_from_hostname(unresolved_host, help, &derived_addr)) {
         DPRINTF_LAYER(COMMD_LAYER, "address taken from host name: %s", ocs::uti::or_null(unresolved_host));

         *unique_hostname = unresolved_host;

         if (copy_addr != nullptr) {
            copy_addr->s_addr = derived_addr.s_addr;
         }

         if (he_copy != nullptr) {
            *he_copy = cl_com_make_hostent(unresolved_host, &derived_addr);
            if (*he_copy == nullptr) {
               unique_hostname->clear();
               DRETURN(CL_RETVAL_MALLOC);
            }
         }

         DRETURN(CL_RETVAL_OK);
      }
   }

   hostlist = cl_com_get_host_list();
   if (hostlist == nullptr) {
      std::optional<cl_com_hostent_t> myhostent;

      DPRINTF_LAYER(COMMD_LAYER, "no global hostlist, resolving without cache");
      if (const int retval = cl_com_gethostbyname(unresolved_host, myhostent, system_error_value);
          retval != CL_RETVAL_OK) {
         DRETURN(retval);
      }
      *unique_hostname = myhostent->name;
      if (copy_addr != nullptr) {
         *copy_addr = myhostent->addresses.front();
      }
      if (he_copy != nullptr) {
         *he_copy = ocs_commlib_hostent_copy(*myhostent);
      }
      DRETURN(CL_RETVAL_OK);
   }

   /* An empty name is resolved without the cache: there an empty name marks an entry looked up by address. The
    * resolver still runs, for the system error it reports; the result is the one a cached failure gives. */
   if (unresolved_host[0] == '\0') {
      std::optional<cl_com_hostent_t> empty_hostent;
      cl_com_gethostbyname(unresolved_host, empty_hostent, system_error_value);
      DRETURN(CL_RETVAL_GETHOSTNAME_ERROR);
   }

   if (cl_commlib_get_thread_state() == CL_NO_THREAD || hostlist->alias_file_changed()) {
      refresh(hostlist.get());
   }


   // Virtual host mapping (an alias for an unresolved host name) would be resolved here; it also needs a check
   // in ocs::comm::HostAliasList::add() that the alias is not taken yet.

   /* Try to find unresolved hostname in hostlist */
   ocs::comm::HostList::Lock host_list_lock = hostlist->lock();

   elem_host = hostlist->find(host_list_lock, unresolved_host);
   if (elem_host == nullptr && !alias_name.empty()) {
      elem_host = hostlist->find(host_list_lock, alias_name);
   }

   if (elem_host != nullptr) {
#if CL_DO_COMMUNICATION_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "found host in cache, unresolved name: %s", ocs::uti::or_null(unresolved_host));
#endif
      if (elem_host->resolved_name.empty()) {
         DRETURN(CL_RETVAL_GETHOSTNAME_ERROR);
      }

      if (copy_addr != nullptr && elem_host->hostent) {
         *copy_addr = elem_host->hostent->addresses.front();
      }
      *unique_hostname = elem_host->resolved_name;
      if (he_copy != nullptr && elem_host->hostent) {
         *he_copy = ocs_commlib_hostent_copy(*elem_host->hostent);
      }
      host_list_lock.unlock();
   } else {
      /* resolve the host and add the host to cache */
      int retval = CL_RETVAL_OK;
      struct timeval now;

      if (alias_name.empty()) {
         DPRINTF_LAYER(COMMD_LAYER, "NOT found in cache, unresolved name: %s", ocs::uti::or_null(unresolved_host));
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "NOT found in cache, aliased name: %s", alias_name.c_str());
      }
      host_list_lock.unlock();

      ocs::comm::HostSpecPtr new_spec(new cl_com_host_spec_t{});
      cl_com_host_spec_t *hostspec = new_spec.get();
      hostspec->unresolved_name = alias_name.empty() ? std::string(unresolved_host) : std::move(alias_name);

      retval = cl_com_gethostbyname(hostspec->unresolved_name.c_str(), hostspec->hostent, system_error_value);
      hostspec->resolve_error = retval;
      gettimeofday(&now, nullptr);
      hostspec->last_resolve_time = now.tv_sec;
      hostspec->creation_time = now.tv_sec;
      if (hostspec->hostent) {
         hostspec->resolved_name = hostspec->hostent->name;
         hostspec->address = hostspec->hostent->addresses.front();
      }

      host_list_lock.lock();

      /*
       * The name was resolved without the lock, so another thread may have added it in the meantime. Then its
       * entry is used, and the own result is dropped: adding the name a second time would leave two entries,
       * and the hash table would find only the second one (CS-3347).
       */
      if (cl_com_host_spec_t *other = hostlist->find(host_list_lock, hostspec->unresolved_name); other != nullptr) {
         DPRINTF_LAYER(COMMD_LAYER, "another thread added the host to the cache meanwhile: %s",
                       hostspec->unresolved_name.c_str());
         hostspec = other;
      } else {
         hostspec = hostlist->append(host_list_lock, std::move(new_spec));
      }

      if (hostspec->resolved_name.empty()) {
         DRETURN(CL_RETVAL_GETHOSTNAME_ERROR);
      }

      if (copy_addr != nullptr && hostspec->hostent) {
         *copy_addr = hostspec->hostent->addresses.front();
      }
      *unique_hostname = hostspec->resolved_name;
      if (he_copy != nullptr && hostspec->hostent) {
         *he_copy = ocs_commlib_hostent_copy(*hostspec->hostent);
      }

      host_list_lock.unlock();
   }
#if CL_DO_COMMUNICATION_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "resolved name: %s", unique_hostname->c_str());
#endif

   if (auto alias = hostlist->aliases().alias_of(*unique_hostname); alias) {
#if CL_DO_COMMUNICATION_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "resolved name aliased to %s", alias->c_str());
#endif
      *unique_hostname = std::move(*alias);
   }

   DRETURN(CL_RETVAL_OK);
}

/** @brief Read the host alias file into a host list
 *
 * Each line holds a main name and its aliases, separated by blanks, tabs, `,` or `;`; lines starting with `#`
 * are comments. The lines are read with ocs_read_line(), so they can have any length (CS-3409); before, a line
 * longer than 4 * LINE_MAX bytes was split and its rest taken for a line with a main name of its own. Empty
 * lines and the indentation of a line are skipped, so different from before an indented `#` line is a comment
 * too instead of a main name that cannot be resolved. A carriage return separates names anywhere in a line;
 * before, everything after the last one of a line was cut off. A main name that cannot be resolved skips its
 * line. The caller holds the lock of the host list; the aliases are changed in the alias table of the list
 * directly, so that no other commlib lock is taken.
 *
 * @param hostlist the list to fill
 * @param lock the token of the host list lock
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_com_read_alias_file(ocs::comm::HostList *hostlist, const ocs::comm::HostList::Lock &lock) {
   SGE_STRUCT_STAT sb;
   FILE *fp;
   // '\r' separates as well: the carriage return of a line with DOS line ends is no part of a name
   const char *alias_delemiters = "\n\r\t ,;";

   if (hostlist == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   hostlist->set_alias_file_changed(false);

   const std::string &alias_file = hostlist->config(lock).host_alias_file;
   if (alias_file.empty()) {
      DPRINTF_LAYER(COMMD_LAYER, "host alias file is not specified");
      return CL_RETVAL_NO_ALIAS_FILE;
   }
   if (SGE_STAT(alias_file.c_str(), &sb)) {
      DPRINTF_LAYER(COMMD_LAYER, "host alias file is not existing");
      return CL_RETVAL_ALIAS_FILE_NOT_FOUND;
   }
   fp = fopen(alias_file.c_str(), "r");
   if (!fp) {
      DPRINTF_LAYER(COMMD_LAYER, "can't open host alias file");
      return CL_RETVAL_OPEN_ALIAS_FILE_FAILED;
   }

   std::string line;
   while (ocs_read_line(fp, line)) {
      // a NUL byte ends the line, as it did with fgets()
      const char *const alias_file_buffer = line.c_str();
      if (alias_file_buffer[0] == '#') {
         DPRINTF_LAYER(COMMD_LAYER, "ignoring comment: %s", ocs::uti::or_null(alias_file_buffer));
         continue;
      }

      DPRINTF_LAYER(COMMD_LAYER, "line: %s", ocs::uti::or_null(alias_file_buffer));
      ocs::uti::Tokenizer tokens{alias_file_buffer, alias_delemiters};
      if (std::optional<std::string> main_name = tokens.next_string()) {
         std::optional<cl_com_hostent_t> he;
         if (cl_com_gethostbyname(main_name->c_str(), he, nullptr) != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "mainname in alias file is not resolvable: %s", main_name->c_str());
            continue;
         }
         while (hostlist->aliases().remove_alias(*main_name)) {
         }

         while (std::optional<std::string> alias = tokens.next_string()) {
            if (hostlist->aliases().add(*alias, *main_name)) {
               DPRINTF_LAYER(COMMD_LAYER, "\"%s\" aliased to \"%s\"", alias->c_str(), main_name->c_str());
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "alias for host exists already: %s", alias->c_str());
            }
         }
      }
   }
   if (fclose(fp) != 0) {
      return CL_RETVAL_CLOSE_ALIAS_FILE_FAILED;
   }

   return CL_RETVAL_OK;
}

/**
 * @brief Re-resolve the cached hosts whose entries have expired
 *
 * The list is locked by one scoped guard while the expired entries are dropped and the entries due for a new
 * resolution are found, released while copies of the entries are resolved, and locked again while the resolved
 * copies are put back. Putting them back replaces only the entries that were copied; an entry another thread
 * added while the copies were resolved stays in the cache (CS-3347).
 *
 * @param list_p the cache
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int ocs::comm::HostResolve::refresh(ocs::comm::HostList *list_p) {
   struct timeval now;

   if (list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   gettimeofday(&now, nullptr);

   ocs::comm::HostList::Lock list_lock = list_p->lock();

   if (list_p->alias_file_changed()) {
      DPRINTF_LAYER(COMMD_LAYER, "host alias file dirty flag is set");
      cl_com_read_alias_file(list_p, list_lock);
   }

   ocs::comm::HostListConfig &config = list_p->config(list_lock);
   if (now.tv_sec == config.last_refresh_time) {
      return CL_RETVAL_OK;
   }
   config.last_refresh_time = now.tv_sec;

   // the resolve loop below runs without the lock of the list, so it must not read the list's data: another
   // thread may change the times meanwhile (CS-3357)
   const unsigned long entry_update_time = config.entry_update_time;
   const unsigned long entry_life_time = config.entry_life_time;
   const unsigned long entry_reresolve_time = config.entry_reresolve_time;

   DPRINTF_LAYER(COMMD_LAYER, "checking host entries");
   DPRINTF_LAYER(COMMD_LAYER, "number of cached host entries: %d", static_cast<int>(list_p->size(list_lock)));

   /* max entry life time reached, remove entry */
   list_p->remove_if(list_lock, [&now, entry_life_time](const cl_com_host_spec_t &elem_host) {
      if (static_cast<time_t>(elem_host.creation_time + entry_life_time) >= now.tv_sec) {
         return false;
      }
      if (!elem_host.unresolved_name.empty()) {
         DPRINTF_LAYER(COMMD_LAYER, "entry life timeout for elem: %s", elem_host.unresolved_name.c_str());
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "entry life timeout for addr");
      }
      return true;
   });

   bool resolve_host = false;
   for (const ocs::comm::HostSpecPtr &elem_host : list_p->entries(list_lock)) {
      if (static_cast<time_t>(elem_host->last_resolve_time + entry_update_time) < now.tv_sec) {
         /* max update timeout is reached, resolving entry */
         if (!elem_host->unresolved_name.empty()) {
            DPRINTF_LAYER(COMMD_LAYER, "update timeout for elem: %s", elem_host->unresolved_name.c_str());
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "update timeout for addr");
         }
         resolve_host = true;
      }

      if (elem_host->resolve_error != CL_RETVAL_OK &&
          static_cast<time_t>(elem_host->last_resolve_time + entry_reresolve_time) < now.tv_sec) {
         /* this is only for hosts with error state */
         if (!elem_host->unresolved_name.empty()) {
            DPRINTF_LAYER(COMMD_LAYER, "reresolve timeout for elem: %s", elem_host->unresolved_name.c_str());
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "reresolve timeout for addr");
         }
         resolve_host = true;
      }
      if (resolve_host) {
         /* we know that we have to resolve at least one host */
         break;
      }
   }
   if (!resolve_host) {
      return CL_RETVAL_OK;
   }

   /* we have to resolve at least one host in this list. Copy the entries and resolve the copies, because we don't
      want to lock the list when hosts are resolved */
   DPRINTF_LAYER(COMMD_LAYER, "do a list copy");
   std::vector<ocs::comm::HostSpecPtr> copies = list_p->copy_entries(list_lock);
   list_lock.unlock();

   for (ocs::comm::HostSpecPtr &copy : copies) {
      cl_com_host_spec_t *elem_host = copy.get();
      if (static_cast<time_t>(elem_host->last_resolve_time + entry_update_time) < now.tv_sec ||
          elem_host->resolve_error != CL_RETVAL_OK) {
         int resolve_error = CL_RETVAL_OK;
         std::optional<cl_com_hostent_t> hostent;

         if (!elem_host->unresolved_name.empty()) {
            DPRINTF_LAYER(COMMD_LAYER, "resolving host: %s", elem_host->unresolved_name.c_str());
            resolve_error = cl_com_gethostbyname(elem_host->unresolved_name.c_str(), hostent, nullptr);
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "resolving addr");
            const struct in_addr *address = elem_host->address ? &*elem_host->address : nullptr;
            resolve_error = cl_com_gethostbyaddr(address, hostent, nullptr);
         }

         // the old result is replaced, a failed lookup leaves none
         elem_host->resolved_name.clear();
         elem_host->hostent = std::move(hostent);
         elem_host->resolve_error = resolve_error;
         elem_host->last_resolve_time = now.tv_sec;
         if (elem_host->hostent) {
            elem_host->resolved_name = elem_host->hostent->name;
            DPRINTF_LAYER(COMMD_LAYER, "host resolved as: %s", elem_host->resolved_name.c_str());
         }
      }
   }

   /* now we have an up-to-date copy of the original host list */
   list_lock.lock();
   list_p->merge_refreshed(list_lock, copies);
   list_lock.unlock();

   DPRINTF_LAYER(COMMD_LAYER, "free list copy");
   return CL_RETVAL_OK;
}

/** @brief The dotted decimal form of an IPv4 address
 *
 * It does not use inet_ntoa(), which is not thread safe on some platforms. Currently only used for an error
 * message.
 *
 * @param addr the address, in network byte order
 * @return the address as text, or an empty string for nullptr
 */
static std::string cl_com_get_ip_string(const struct in_addr *addr) {
   unsigned long ip, A, B, C, D;

   if (addr == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "one of the parameters is nullptr");
      return {};
   }

   ip = (unsigned long) ntohl(addr->s_addr);

   A = ip / (256 * 256 * 256);
   B = (ip - (A * 256 * 256 * 256)) / (256 * 256);
   C = (ip - (A * 256 * 256 * 256) - (B * 256 * 256)) / 256;
   D = ip - (A * 256 * 256 * 256) - (B * 256 * 256) - (C * 256);

   std::string ip_text;
   ocs::uti::sprintf_assign(ip_text, "%ld.%ld.%ld.%ld", A, B, C, D);
   return ip_text;
}

/**
 * @brief Resolve an address back to a name, through the cache
 *
 * The host list is locked by one scoped guard while the cache is searched and again while a newly resolved entry
 * is appended; the name service is called without the lock (CS-3347). On an error nothing is returned in
 * @p he_copy, also when the name the address resolved to does not resolve back to it.
 *
 * @param addr the address
 * @param unique_hostname receives the canonical name; it is cleared on entry, so it is empty after an error
 * @param he_copy receives a copy of the resolver result, may be nullptr
 * @param system_error_val receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int cl_com_cached_gethostbyaddr_resolve(struct in_addr *addr, std::string *unique_hostname,
                                               struct hostent **he_copy, int *system_error_val) {
   std::shared_ptr<ocs::comm::HostList> hostlist;
   int resolve_name_ok = 0;

   if (unique_hostname != nullptr) {
      unique_hostname->clear();
   }
   if (addr == nullptr || unique_hostname == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   if (he_copy != nullptr && *he_copy != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   hostlist = cl_com_get_host_list();
   if (hostlist == nullptr) {
      std::optional<cl_com_hostent_t> hostent;

      DPRINTF_LAYER(COMMD_LAYER, "no global hostlist, resolving without cache");
      if (const int retval = cl_com_gethostbyaddr(addr, hostent, system_error_val); retval != CL_RETVAL_OK) {
         return retval;
      }
      *unique_hostname = hostent->name;
      if (he_copy != nullptr) {
         *he_copy = ocs_commlib_hostent_copy(*hostent);
      }
      return CL_RETVAL_OK;
   }

   if (cl_commlib_get_thread_state() == CL_NO_THREAD || hostlist->alias_file_changed()) {
      ocs::comm::HostResolve::refresh(hostlist.get());
   }

   ocs::comm::HostList::Lock host_list_lock = hostlist->lock();
   if (const cl_com_host_spec_t *elem_host = hostlist->find_address(host_list_lock, *addr); elem_host != nullptr) {
      if (elem_host->resolved_name.empty()) {
         DPRINTF_LAYER(COMMD_LAYER, "found addr in cache - not resolvable");
         return CL_RETVAL_GETHOSTADDR_ERROR;
      }
#if CL_DO_COMMUNICATION_DEBUG
      DPRINTF_LAYER(COMMD_LAYER, "found addr in cache, resolved name: %s", elem_host->resolved_name.c_str());
#endif

      *unique_hostname = elem_host->resolved_name;
      if (he_copy != nullptr && elem_host->hostent) {
         *he_copy = ocs_commlib_hostent_copy(*elem_host->hostent);
      }
      host_list_lock.unlock();
   } else {
      /* resolve the host and add the host to cache */
      struct timeval now;

      int retval = CL_RETVAL_OK;
      std::string hostname;
      DPRINTF_LAYER(COMMD_LAYER, "addr NOT found in cache");
      host_list_lock.unlock();

      // an entry looked up by address has no unresolved name
      ocs::comm::HostSpecPtr new_spec(new cl_com_host_spec_t{});
      cl_com_host_spec_t *hostspec = new_spec.get();

      hostspec->address = *addr;

      /* resolve host with cl_com_gethostbyaddr() */
      retval = cl_com_gethostbyaddr(addr, hostspec->hostent, system_error_val);
      hostspec->resolve_error = retval;
      gettimeofday(&now, nullptr);
      hostspec->last_resolve_time = now.tv_sec;
      hostspec->creation_time = now.tv_sec;

      if (hostspec->hostent) {
         // the entry is not in the list yet, so the name stays valid while the name is resolved
         const char *addr_name = hostspec->hostent->name.c_str();
         /* CHECK for correct resolving */
         retval = ocs::comm::HostResolve::cached_by_name(addr_name, &hostname, nullptr, he_copy, nullptr);
         if (retval != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "can't resolve host name %s", ocs::uti::or_null(addr_name));
            sge_free_hostent(he_copy);
            hostspec->resolve_error = CL_RETVAL_GETHOSTADDR_ERROR;
            /* add dummy host entry */
            host_list_lock.lock();
            hostlist->append(host_list_lock, std::move(new_spec));
            return CL_RETVAL_GETHOSTADDR_ERROR;
         }
         resolve_name_ok = 1;
         if (const auto alias = hostlist->aliases().alias_of(addr_name); alias) {
            DPRINTF_LAYER(COMMD_LAYER, "resolved addr name aliased to %s", alias->c_str());
            if (ocs::comm::HostResolve::compare(hostname.c_str(), alias->c_str()) != CL_RETVAL_OK) {
               resolve_name_ok = 0;
            }
         } else {
            if (ocs::comm::HostResolve::compare(hostname.c_str(), addr_name) != CL_RETVAL_OK &&
                strcasecmp(addr_name, "localhost") != 0) {
               resolve_name_ok = 0;
            }
         }

         /* if names are not equal -> report error */
         if (resolve_name_ok != 1) {     /* hostname compare OK ? */

            /* create application error message */
            const std::string help = cl_com_get_ip_string(addr);
            std::string error_text;
            ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_ADDR_NAME_RESOLVE_HOST_ERROR_SSSS,
                                     help.c_str(),
                                     addr_name,
                                     hostname.c_str(),
                                     addr_name);

            sge_free_hostent(he_copy);
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_GETHOSTADDR_ERROR, error_text.c_str());
            hostspec->resolve_error = CL_RETVAL_GETHOSTADDR_ERROR;

            /* add dummy host entry */
            host_list_lock.lock();
            hostlist->append(host_list_lock, std::move(new_spec));
            return CL_RETVAL_GETHOSTADDR_ERROR;
         }
         /* if names are equal -> perfect ! , return resolved hostname */
         *unique_hostname = std::move(hostname);
      } else {
         /* add dummy host entry */
         host_list_lock.lock();
         hostlist->append(host_list_lock, std::move(new_spec));
         return CL_RETVAL_GETHOSTADDR_ERROR;
      }
      // a successful resolution of an address is not cached, as before
   }
#if CL_DO_COMMUNICATION_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "resolved name: %s", unique_hostname->c_str());
#endif
   if (auto alias = hostlist->aliases().alias_of(*unique_hostname); alias) {
      DPRINTF_LAYER(COMMD_LAYER, "resolved name aliased to %s", alias->c_str());
      *unique_hostname = std::move(*alias);
   }
   return CL_RETVAL_OK;
}

/** @brief Resolve an address, through the cache, with the name format as fallback
 *
 * Resolves an address, and only if that does not work builds a name from the format.
 *
 * The format cannot be tried first here. In the other direction a name can be held
 * against the format and either fits it or does not, but every address fits: nothing
 * about 192.168.125.22 says whether it belongs to a host the name service knows or to
 * a client named after its address. Building a name for every address would rename
 * every host in the cluster and none of them would match what they announce.
 *
 * As a fallback it is unambiguous. An address the name service can resolve keeps the
 * name it has; only an address nothing knows about is given the name the format makes
 * of it, which is exactly the case the format exists for.
 *
 * @param addr the address to resolve
 * @param unique_hostname receives the canonical name; it is cleared on entry, so it is empty after an error
 * @param he_copy receives a copy of the resolver result, may be nullptr; `*he_copy` must be nullptr, a result the
 *        caller still holds there is a parameter error and is left alone (CS-3468)
 * @param system_error_val receives `errno`, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int ocs::comm::HostResolve::cached_by_addr(struct in_addr *addr, std::string *unique_hostname,
                                           struct hostent **he_copy, int *system_error_val) {
   DENTER(COMMD_LAYER);
   // the caller's hostent is not ours to free: refuse it before the fallback below could (CS-3468)
   if (he_copy != nullptr && *he_copy != nullptr) {
      if (unique_hostname != nullptr) {
         unique_hostname->clear();
      }
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
      DRETURN(CL_RETVAL_PARAMS);
   }
   const int ret = cl_com_cached_gethostbyaddr_resolve(addr, unique_hostname, he_copy, system_error_val);
   if (ret == CL_RETVAL_OK || addr == nullptr || unique_hostname == nullptr) {
      DRETURN(ret);
   }

   const char *format = cl_commlib_get_address_from_hostname();
   if (format == nullptr) {
      DRETURN(ret);
   }

   // the step above reports a failure and left the name empty; a resolver result it made itself goes first
   if (he_copy != nullptr && *he_copy != nullptr) {
      sge_free_hostent(he_copy);
   }

   std::string built_name = cl_com_hostname_from_address(addr, format);
   if (built_name.empty()) {
      DRETURN(ret);
   }

   DPRINTF_LAYER(COMMD_LAYER, "address does not resolve, name built from it: %s", built_name.c_str());

   if (he_copy != nullptr) {
      *he_copy = cl_com_make_hostent(built_name.c_str(), addr);
      if (*he_copy == nullptr) {
         DRETURN(CL_RETVAL_MALLOC);
      }
   }
   *unique_hostname = std::move(built_name);

   DRETURN(CL_RETVAL_OK);
}


#if CL_DO_COMMUNICATION_DEBUG
/** @brief Write a resolver result to the log
 * @param hostent_p the result
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for nullptr or a result without address
 */
int ocs::comm::HostResolve::print_host_info(const cl_com_hostent_t *hostent_p) {
   if (hostent_p == nullptr || hostent_p->addresses.empty()) {
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
      return CL_RETVAL_PARAMS;
   }

   DPRINTF_LAYER(COMMD_LAYER, "official name of host : %s", hostent_p->name.c_str());
   for (const std::string &alias : hostent_p->aliases) {
      DPRINTF_LAYER(COMMD_LAYER, "alias                 : %s", alias.c_str());
   }
   return CL_RETVAL_OK;
}
#endif
